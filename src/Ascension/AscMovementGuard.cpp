// Movement tamper reports. NOT in the genuine DLL (see README, "Deliberate differences").
//
// The genuine DLL reports click-to-move driven from outside Ascension.exe (AscUnitSelect, 0x727400) and
// IsOutdoors called from outside it (AscAttachFixes, 0x71B7F0). Position hacks need neither. Two reports,
// both CMSG 0x51F {"Descension: <category>", <category>, <text>}, each at most once per 10 s:
//
// 1. "SendMovementPacket" -- an injected caller of the movement sender (an injected teleport writes the
//    movement block position, then sends MSG_MOVE_HEARTBEAT 0xEE itself).
//      0x71F0C0 CGUnit_C::SendMovementPacket, __thiscall(unit, u32 time, u32 opcode, float, int, int, int,
//               u32), retn 0x1C at 0x71F167, prologue 55 8B EC 83 EC 20 53 56 (6 bytes moved).
//      A call whose return address is neither in Ascension.exe (0x400000..0xDFCBFF) nor in this DLL is
//      reported with the opcode and the caller's module. AscMovementForce's own heartbeats are not.
//
// 2. "Teleport" -- the player's position changed where the client never moves it. Memory-editor tables
//    write x, y, z into the movement block and let the client's own next heartbeat carry it, so nothing
//    external is ever called. The client moves the player in two places only, both bracketed by
//    AscMovementGuard::Begin / End:
//      - while it processes a received packet (CNetClient.cpp, ProcessMessageDetour): teleports, splines
//        (taxi, charge, jump), knockbacks, transports and vehicles from the server;
//      - in its per-frame movement step 0x6F1490 (AscMovementForce's Hook6F1490): transports
//        (MovementMoveTransports 0x74B6E0, elevators included), CMovement::MoveUnit 0x6F09F0 (input,
//        falling, splines), the active player 0x721B90, then AscMovementForce's forces.
//    The movement block's raw position (+0x10; relative to the transport while one is set) is recorded at
//    the end of each bracket and compared at the start of the next and after each world render (after
//    0x4F6F90). A change of more than 50 yd in between is reported; a smaller one is accepted (short fast
//    abilities -- blinks, charges, leaps -- can outrun any mount). No speed is modelled, so flight paths,
//    elevators and speed effects cannot trip it.
//    Taken as legitimate, never reported:
//      - a new active player, a new map (0xADFBC4), or a new transport GUID (+0x08 / +0x0C). The client
//        keeps the transport only there -- it never sets MOVEMENTFLAG_ONTRANSPORT (0x200) in +0x44 -- and
//        game-object code attaches / detaches elevators outside the step (0x6F0C70 / 0x74B750 from
//        0x70FFD0, 0x710460, 0x7125F0), converting the raw position between world and transport space;
//      - after SMSG_NEW_WORLD (0x3E) / SMSG_TRANSFER_PENDING (0x3F) (120 s) or MSG_MOVE_TELEPORT (0xC5) /
//        MSG_MOVE_TELEPORT_ACK (0xC7) / SMSG_LOGIN_VERIFY_WORLD (0x236) (3 s) that did not place the player
//        while processed, every change until 2 s after the landing (the first move of more than a yard or
//        new map / transport / player, applied later -- possibly in several steps). A far teleport
//        (Dungeon Finder, summons, instance portals) switches the map inside the packet but places the
//        player after the loading screen, so a map change in the packet still opens the window;
//      - the same window (120 s) after every world entry (login and each loading screen).
//
// Neither report can see a hack that patches this module out, or one that moves the player from inside
// the brackets; the server's own distance-versus-speed check remains the authority.
#include <Ascension/AscBindings.hpp>
#include <Ascension/AscMovementGuard.hpp>
#include <Ascension/AscRuntime.hpp>
#include <Ascension/AscScript.hpp>
#include <Windows.h>
#include <intrin.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    const uintptr_t kExeBegin = 0x400000, kExeEnd = 0xDFCC00;   // Ascension.exe image (as the CTM check)
    const uint32_t kReportIntervalMs = 10000;
    bool g_installed = false;

    uint32_t Now() { return reinterpret_cast<uint32_t(__cdecl*)()>(0x86AE20)(); }

    // At most one report per category every 10 s.
    struct Limiter
    {
        bool sent = false;
        uint32_t last = 0;
        bool Allow()
        {
            const uint32_t now = Now();
            if (sent && now - last < kReportIntervalMs)
                return false;
            sent = true;
            last = now;
            return true;
        }
    };

    void Report(const char* category, const char* text)
    {
        // The first string is the one the server shows to GMs, so it names the detection.
        char source[64];
        snprintf(source, sizeof(source), "Descension: %s", category);
        AscScript::Packet(0x51F).Str(source).Str(category).Str(text).Send();
    }

    // ---- 1. external SendMovementPacket callers ----------------------------------------------------------
    uintptr_t g_selfBegin = 0, g_selfEnd = 0;
    Limiter g_callerLimit;

    void FindSelf()
    {
        const uint8_t* base = reinterpret_cast<const uint8_t*>(&__ImageBase);
        const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + __ImageBase.e_lfanew);
        g_selfBegin = reinterpret_cast<uintptr_t>(base);
        g_selfEnd = g_selfBegin + nt->OptionalHeader.SizeOfImage;
    }

    bool Trusted(uintptr_t at)
    {
        return (at >= kExeBegin && at < kExeEnd) || (at >= g_selfBegin && at < g_selfEnd);
    }

    // "<module>.dll", or "unmapped code at 0x........" for manually mapped / allocated code.
    void CallerName(uintptr_t at, char* out, size_t n)
    {
        HMODULE module = nullptr;
        char path[MAX_PATH];
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(at), &module) &&
            GetModuleFileNameA(module, path, sizeof(path)))
        {
            const char* name = path;
            for (const char* c = path; *c; ++c)
                if (*c == '\\' || *c == '/')
                    name = c + 1;
            snprintf(out, n, "%s", name);
            return;
        }
        snprintf(out, n, "unmapped code at 0x%08X", static_cast<unsigned>(at));
    }

    typedef int(__fastcall* Fn71F0C0_t)(void*, void*, uint32_t, uint32_t, float, int, int, int, uint32_t);
    Fn71F0C0_t g_71F0C0 = nullptr;
    int __fastcall Detour71F0C0(void* unit, void* edx, uint32_t time, uint32_t opcode, float value, int a, int b, int c, uint32_t d)
    {
        const uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        if (!Trusted(caller) && g_callerLimit.Allow())
        {
            char who[MAX_PATH + 32], text[MAX_PATH + 128];
            CallerName(caller, who, sizeof(who));
            snprintf(text, sizeof(text), "External call to SendMovementPacket (opcode 0x%X) from %s. Hacker/botter.", opcode, who);
            Report("SendMovementPacket", text);
        }
        return g_71F0C0(unit, edx, time, opcode, value, a, b, c, d);
    }

    // ---- 2. position changes outside the client's movement code ------------------------------------------
    const float kReportDistance = 50.0f;   // short fast abilities (blinks, charges, leaps) stay below it
    const uint32_t kSettleMs = 2000;

    struct Sample
    {
        uint8_t* player = nullptr;
        uint32_t map = 0;
        uint64_t transport = 0;
        float pos[3] = {0.0f, 0.0f, 0.0f};
    };

    bool Take(Sample& s)
    {
        s.player = AscScript::ActivePlayer();
        if (!s.player)
            return false;
        const uint8_t* m = *reinterpret_cast<uint8_t* const*>(s.player + 0xD8);
        if (!m)
            return false;
        s.map = *reinterpret_cast<const uint32_t*>(0xADFBC4);
        s.transport = *reinterpret_cast<const uint64_t*>(m + 0x08);
        memcpy(s.pos, m + 0x10, sizeof(s.pos));
        return true;
    }

    float Distance(const float* a, const float* b)
    {
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return sqrtf(dx * dx + dy * dy + dz * dz);
    }

    bool g_valid = false;
    Sample g_legit;                   // where the client's own code last left the player
    float g_beginPos[3];              // at the start of the open bracket
    uint32_t g_pendingUntil = 0;      // a server teleport announced, not landed yet
    float g_pendingPos[3];
    int g_depth = 0;                  // nested brackets
    Limiter g_jumpLimit;

    bool SameState(const Sample& s)
    {
        return g_valid && s.player == g_legit.player && s.map == g_legit.map && s.transport == g_legit.transport;
    }

    // Compare against the last legitimate position; afterwards the current one is the reference.
    void Check()
    {
        Sample s;
        if (!Take(s))
        {
            g_valid = false;
            return;
        }
        if (g_pendingUntil)
        {
            // A server teleport is landing: every change is absorbed. The first move of more than a yard (or
            // any state change) is the landing; the window then stays open 2 s more, as the client may place
            // the player in several steps while it finishes the load.
            const uint32_t now = Now();
            if (static_cast<int32_t>(now - g_pendingUntil) >= 0)
                g_pendingUntil = 0;
            else if (!SameState(s) || Distance(s.pos, g_pendingPos) > 1.0f)
            {
                const uint32_t settle = (now + kSettleMs) | 1;
                if (static_cast<int32_t>(settle - g_pendingUntil) < 0)
                    g_pendingUntil = settle;
                memcpy(g_pendingPos, s.pos, sizeof(g_pendingPos));
            }
        }
        else if (SameState(s))
        {
            const float moved = Distance(s.pos, g_legit.pos);
            if (moved > kReportDistance && g_jumpLimit.Allow())
            {
                char text[256];
                snprintf(text, sizeof(text),
                         "Position changed by %.1f yd outside the client's movement code on map %u%s: "
                         "(%.1f, %.1f, %.1f) -> (%.1f, %.1f, %.1f). Hacker/botter.",
                         moved, s.map, s.transport ? " on a transport" : "", g_legit.pos[0], g_legit.pos[1],
                         g_legit.pos[2], s.pos[0], s.pos[1], s.pos[2]);
                Report("Teleport", text);
            }
        }
        g_valid = true;
        g_legit = s;
    }

    void OnFrame()   // after 0x4F6F90
    {
        if (g_installed && g_depth == 0)
            Check();
    }

    // A server teleport is about to place the player: absorb changes until it has landed (see Check).
    void ArmLanding(uint32_t ms, const float* from)
    {
        g_pendingUntil = (Now() + ms) | 1;   // never 0
        memcpy(g_pendingPos, from, sizeof(g_pendingPos));
    }

    void OnLeave() { g_valid = false; g_pendingUntil = 0; g_depth = 0; }

    // Every world entry (login and each loading screen) is followed by the client placing the player, which
    // may happen after these callbacks and outside every bracket.
    void OnEnter()
    {
        Sample s;
        const bool have = Take(s);
        g_valid = have;
        if (have)
            g_legit = s;
        ArmLanding(120000, have ? s.pos : g_legit.pos);
    }

    void Init()
    {
        // Verified against Ascension.exe md5 d7c1f847... (D:\WoW\Coa, Coa-Dev, CDN loose): these 8 bytes at
        // 0x71F0C0, retn 0x1C at 0x71F167, 17 direct callers in .text. A client build that moves the function
        // leaves both reports out instead of patching the wrong code.
        static const uint8_t kPrologue[] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x20, 0x53, 0x56};
        if (memcmp(reinterpret_cast<const void*>(0x71F0C0), kPrologue, sizeof(kPrologue)) != 0)
            return;
        FindSelf();
        g_71F0C0 = reinterpret_cast<Fn71F0C0_t>(AscRuntime::Detour(0x71F0C0, 6, reinterpret_cast<void*>(&Detour71F0C0)));
        AscRuntime::OnAfter4F6F90(&OnFrame);
        AscRuntime::OnEnterWorld(&OnEnter);
        AscRuntime::OnAfterEnterWorld(&OnEnter);
        AscRuntime::OnLeaveWorld(&OnLeave);
        g_installed = true;
    }

    AscBindings::Module s_module(nullptr, 0, &Init);
}

void AscMovementGuard::Begin()
{
    if (!g_installed || g_depth++ != 0)
        return;
    Check();   // a change made since the last bracket is not the client's
    memcpy(g_beginPos, g_legit.pos, sizeof(g_beginPos));
}

void AscMovementGuard::End(int32_t opcode)
{
    if (!g_installed || g_depth == 0 || --g_depth != 0)
        return;
    uint32_t wait = 0;
    switch (opcode)
    {
        case 0x3E: case 0x3F: wait = 120000; break;             // SMSG_NEW_WORLD / SMSG_TRANSFER_PENDING
        case 0xC5: case 0xC7: case 0x236: wait = 3000; break;   // MSG_MOVE_TELEPORT(_ACK) / SMSG_LOGIN_VERIFY_WORLD
        default: break;                                         // -1: the movement step
    }
    Sample s;
    const bool have = Take(s);
    // Only a position change of the same player counts as the packet having placed it. A far teleport
    // (Dungeon Finder, summons, instance portals) switches the map here but places the player after the
    // loading screen, outside every bracket: that placement is the landing, not a tamper.
    const bool placed = have && g_valid && s.player == g_legit.player && Distance(s.pos, g_beginPos) > 0.001f;
    g_valid = have;
    if (have)
        g_legit = s;   // whatever the client did in the bracket is its own doing
    if (!wait || placed)
        return;
    ArmLanding(wait, have ? s.pos : g_beginPos);
}
