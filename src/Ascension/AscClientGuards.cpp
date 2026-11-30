// Two small client guards from the original's init.
//
//   FUN_10a4c0c0: NOPs the 11 bytes at 0x68E4AD (`mov eax,[ebp+8] / push eax / mov ecx,esi / call 0x682D00`).
//     Registered by FUN_10a60cd0 in the after-0x52A980 list (AscRuntime::OnAfter52A980), and applied by the
//     memory guard FUN_10a3abd0 (after 0x403340, AscRuntime::OnAfter403340).
//     Divergence from the genuine DLL: the original queried K32GetProcessMemoryInfo every frame and
//     immediately forced a UI reload (*0xBD0791 = 1) plus re-patched 0x68E4AD on every frame whenever
//     WorkingSetSize exceeded 3200 MB (0xC80), which caused unnecessary reloads and reload loops.
//     Here we poll at most every 2 s, patch 0x68E4AD once, run Lua GC + heap compaction + working-set trim
//     first (30 s cooldown), and only trigger an emergency reload (120 s cooldown) if free 32-bit virtual
//     address space remains below 256 MB after reclamation.
//   0x8540D0 -> FUN_10296fd0 (hook object 0x10BCB928): the client's `string` library registration is
//     replaced by one with an extra function, string.toboolean (FUN_10297280); the client's own
//     luaL_register at 0x8540D7 is NOPed (19 bytes) before the original runs.
#include <Ascension/AscBindings.hpp>
#include <Ascension/AscLua.hpp>
#include <Ascension/AscRuntime.hpp>
#include <cstdint>
#include <cstring>
#include <windows.h>
#include <psapi.h>

namespace
{
    constexpr ULONGLONG kPollIntervalMs = 2000;
    constexpr ULONGLONG kReclaimCooldownMs = 30000;
    constexpr ULONGLONG kReloadCooldownMs = 120000;
    constexpr SIZE_T kSoftWorkingSetLimitMB = 0xC80;           // 3200 MB
    constexpr DWORDLONG kSoftAvailVirtualBytes = 384ULL << 20; // 384 MB free VA
    constexpr DWORDLONG kEmergencyAvailVirtualBytes = 256ULL << 20; // 256 MB free VA

    bool g_patched68E4AD = false;
    ULONGLONG g_lastCheckMs = 0;
    ULONGLONG g_lastReclaimMs = 0;
    ULONGLONG g_lastReloadMs = 0;

    bool WriteCode(uint32_t at, const void* bytes, size_t n)
    {
        DWORD old;
        if (!VirtualProtect(reinterpret_cast<void*>(at), n, PAGE_EXECUTE_READWRITE, &old))
            return false;
        memcpy(reinterpret_cast<void*>(at), bytes, n);
        VirtualProtect(reinterpret_cast<void*>(at), n, old, &old);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), n);
        return true;
    }

    void SkipCall68E4AD()   // FUN_10a4c0c0
    {
        if (g_patched68E4AD)
            return;
        uint8_t nops[11];
        memset(nops, 0x90, sizeof(nops));
        if (WriteCode(0x68E4AD, nops, sizeof(nops)))   // HOOKED 0x68E4AD
            g_patched68E4AD = true;
    }

    void MemoryGuard()   // FUN_10a3abd0 (optimized: throttled + soft reclaim before emergency reload)
    {
        if (*reinterpret_cast<const uint8_t*>(0xBD0792) == 0 || *reinterpret_cast<const uint8_t*>(0xBD0791) != 0)
            return;

        const ULONGLONG now = GetTickCount64();
        if (g_lastCheckMs != 0 && now - g_lastCheckMs < kPollIntervalMs)
            return;
        g_lastCheckMs = now;

        const HANDLE self = GetCurrentProcess();
        PROCESS_MEMORY_COUNTERS pmc = {};
        if (!K32GetProcessMemoryInfo(self, &pmc, sizeof(pmc)))
            return;

        MEMORYSTATUSEX ms = {};
        ms.dwLength = sizeof(ms);
        const bool hasVirtual = GlobalMemoryStatusEx(&ms) != 0;

        const bool highWorkingSet = (pmc.WorkingSetSize >> 20) > kSoftWorkingSetLimitMB;
        const bool lowVirtual = hasVirtual && ms.ullAvailVirtual < kSoftAvailVirtualBytes;
        if (!highWorkingSet && !lowVirtual)
            return;

        if (g_lastReclaimMs == 0 || now - g_lastReclaimMs >= kReclaimCooldownMs)
        {
            g_lastReclaimMs = now;
            if (AscLua::GetState() != nullptr)
                AscLua::Execute("collectgarbage('collect')", "MemoryGuard", nullptr);
            HeapCompact(GetProcessHeap(), 0);
            SetProcessWorkingSetSize(self, static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
        }

        if (hasVirtual && GlobalMemoryStatusEx(&ms) && ms.ullAvailVirtual < kEmergencyAvailVirtualBytes)
        {
            if (g_lastReloadMs == 0 || now - g_lastReloadMs >= kReloadCooldownMs)
            {
                g_lastReloadMs = now;
                SkipCall68E4AD();
                *reinterpret_cast<uint8_t*>(0xBD0791) = 1;
            }
        }
    }

    // FUN_10297280 string.toboolean(v)
    int ToBoolean(lua_State* L)
    {
        const int type = AscLua::lua_type(L, 1);
        if (type == 1)   // boolean
        {
            AscLua::lua_pushboolean(L, AscLua::lua_toboolean(L, 1) != 0);
            return 1;
        }
        if (type == 3)   // number, truncated
        {
            const double d = reinterpret_cast<double(__cdecl*)(lua_State*, int)>(0x84FAB0)(L, 1);
            AscLua::lua_pushboolean(L, static_cast<int32_t>(d) != 0);
            return 1;
        }
        const char* s = reinterpret_cast<const char*(__cdecl*)(lua_State*, int, size_t*)>(0x84F9F0)(L, 1, nullptr);
        const bool yes = *s && (strcmp(s, "true") == 0 || strcmp(s, "1") == 0 || strcmp(s, "on") == 0 || strcmp(s, "t") == 0);
        AscLua::lua_pushboolean(L, yes);
        return 1;
    }

    struct LuaReg { const char* name; lua_CFunction fn; };
    LuaReg g_string[17];   // the client's 15 (0xA478E0) + toboolean + the terminator

    typedef int(__cdecl* Fn8540D0_t)(lua_State*);
    Fn8540D0_t g_8540D0 = nullptr;
    int __cdecl OpenString(lua_State* L)   // FUN_10296fd0
    {
        memcpy(g_string, reinterpret_cast<const void*>(0xA478E0), 0x80);   // 16 entries incl. the terminator
        g_string[15] = {"toboolean", &ToBoolean};
        g_string[16] = {nullptr, nullptr};
        reinterpret_cast<void(__cdecl*)(lua_State*, const char*, const LuaReg*)>(0x84FDD0)(L, "string", g_string);
        uint8_t nops[19];
        memset(nops, 0x90, sizeof(nops));
        WriteCode(0x8540D7, nops, sizeof(nops));
        return g_8540D0(L);
    }

    void Init()
    {
        AscRuntime::OnAfter52A980(&SkipCall68E4AD);
        AscRuntime::OnAfter403340(&MemoryGuard);
        g_8540D0 = reinterpret_cast<Fn8540D0_t>(AscRuntime::Detour(0x8540D0, 7, reinterpret_cast<void*>(&OpenString)));
    }
    AscBindings::Module s_module(nullptr, 0, &Init);
}
