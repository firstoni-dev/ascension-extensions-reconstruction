// Movement tamper reports. NOT in the genuine DLL (see README, "Deliberate differences").
//
// The genuine DLL reports click-to-move driven from outside Ascension.exe (AscUnitSelect, 0x727400) and
// IsOutdoors called from outside it (AscAttachFixes, 0x71B7F0). Position hacks need neither. Two reports,
// both CMSG 0x51F {"Ascension", <category>, <text>}, each at most once per 10 s:
//
// 1. "SendMovementPacket" -- an injected caller of the movement sender (an injected teleport writes the
//    movement block position, then sends MSG_MOVE_HEARTBEAT 0xEE itself).
//      0x71F0C0 CGUnit_C::SendMovementPacket, __thiscall(unit, u32 time, u32 opcode, float, int, int, int,
//               u32), retn 0x1C at 0x71F167, prologue 55 8B EC 83 EC 20 53 56 (6 bytes moved).
//      A call whose return address is neither in Ascension.exe (0x400000..0xDFCBFF) nor in this DLL is
//      reported with the opcode and the caller's module. AscMovementForce's own heartbeats are not.
//
// 2. "Teleport" -- a position jump no movement could make, whoever wrote it. Memory-editor tables (Cheat
//    Engine / Devil Engine) write x, y, z into the movement block and let the client's own next heartbeat
//    carry it, so nothing external is ever called. Checked after every world render (after 0x4F6F90) and
//    before every received packet:
//      position   world position (vtable +0x2C) off a transport; the movement block's raw +0x10 (relative
//                 to the transport) while MOVEMENTFLAG_ONTRANSPORT (0x200 in +0x44) is set
//      speed      the largest of the movement block's speeds (+0x90 walk, +0x94 run, +0x98 run back, +0x9C
//                 swim, +0xA0 swim back, +0xA4 flight, +0xA8 flight back, as CMovement::CalcCurrentSpeed
//                 0x987570 reads them), the active spline's (+0xBC: length +0x38 / duration ms +0x2C *
//                 1000), at least 60 yd/s while falling (0x3000 in +0x44), plus AscMovementForce's forces
//      allowed    since the last check: 2 x speed x elapsed + 5 yd; since the start of the current 1 s
//                 window: 2 x the window's top speed x elapsed + 10 yd. Either exceeded is a report.
//    The client's own changes are taken as legitimate, never checked:
//      - any move made while it processes a received packet (bracketed by ProcessMessageDetour);
//      - after SMSG_NEW_WORLD (0x3E) / SMSG_TRANSFER_PENDING (0x3F) (60 s) or MSG_MOVE_TELEPORT (0xC5) /
//        MSG_MOVE_TELEPORT_ACK (0xC7) / SMSG_LOGIN_VERIFY_WORLD (0x236) (3 s) that did not move the player
//        itself, the first move of more than a yard (the landing);
//      - a new active player, a new map (0xADFBC4), getting on or off a transport, a spline of zero
//        duration.
//
// Neither report can see a hack that patches this module out; the server's own distance-versus-speed
// check (positions it receives against the teleports it issued) remains the authority.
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
float AscMovementForce_PlayerSpeed();   // AscMovementForce.cpp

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
        AscScript::Packet(0x51F).Str("Ascension").Str(category).Str(text).Send();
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

    // ---- 2. position jumps ---------------------------------------------------------------------------------
    const uint32_t kOnTransport = 0x200, kFalling = 0x3000;
    const float kFallSpeed = 60.0f, kSpeedFactor = 2.0f, kFrameSlack = 5.0f, kWindowSlack = 10.0f;
    const uint32_t kWindowMs = 1000;

    struct Sample
    {
        uint8_t* player = nullptr;
        uint32_t map = 0;
        bool onTransport = false;
        float pos[3] = {0.0f, 0.0f, 0.0f};
        float speed = 0.0f;   // yards per second; INFINITY for a zero-duration spline
    };

    bool Take(Sample& s)
    {
        s.player = AscScript::ActivePlayer();
        if (!s.player)
            return false;
        const uint8_t* m = *reinterpret_cast<uint8_t* const*>(s.player + 0xD8);
        if (!m)
            return false;
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(m + 0x44);
        s.map = *reinterpret_cast<const uint32_t*>(0xADFBC4);
        s.onTransport = (flags & kOnTransport) != 0;
        if (s.onTransport)
            memcpy(s.pos, m + 0x10, sizeof(s.pos));
        else
            reinterpret_cast<void(__thiscall*)(uint8_t*, float*)>((*reinterpret_cast<void***>(s.player))[0x2C / 4])(s.player, s.pos);

        float v = 0.0f;
        for (uint32_t off = 0x90; off <= 0xA8; off += 4)
            v = (std::max)(v, *reinterpret_cast<const float*>(m + off));
        if (flags & kFalling)
            v = (std::max)(v, kFallSpeed);
        if (const uint8_t* spline = *reinterpret_cast<const uint8_t* const*>(m + 0xBC))
        {
            const uint32_t ms = *reinterpret_cast<const uint32_t*>(spline + 0x2C);
            const float length = *reinterpret_cast<const float*>(spline + 0x38);
            v = ms ? (std::max)(v, length / static_cast<float>(ms) * 1000.0f) : INFINITY;
        }
        s.speed = v + AscMovementForce_PlayerSpeed();
        return true;
    }

    float Distance(const float* a, const float* b)
    {
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return sqrtf(dx * dx + dy * dy + dz * dz);
    }

    bool g_valid = false;
    Sample g_last;                    // the last check
    uint32_t g_lastTime = 0;
    float g_windowPos[3];             // the start of the current window
    uint32_t g_windowTime = 0;
    float g_windowSpeed = 0.0f;       // its top speed so far
    uint32_t g_pendingUntil = 0;      // a server teleport announced, not landed yet
    float g_pendingPos[3];
    int g_depth = 0;                  // nested packet processing
    Limiter g_jumpLimit;

    void Rebase(const Sample& s, uint32_t now)
    {
        g_valid = true;
        g_last = s;
        g_lastTime = now;
        memcpy(g_windowPos, s.pos, sizeof(g_windowPos));
        g_windowTime = now;
        g_windowSpeed = s.speed;
    }

    void ReportJump(const float* from, const Sample& s, float moved, uint32_t ms, float allowed)
    {
        if (!g_jumpLimit.Allow())
            return;
        char text[256];
        snprintf(text, sizeof(text),
                 "Position jump of %.1f yd in %u ms (allowed %.1f) on map %u%s: (%.1f, %.1f, %.1f) -> (%.1f, %.1f, %.1f). Hacker/botter.",
                 moved, ms, allowed, s.map, s.onTransport ? " on a transport" : "", from[0], from[1], from[2], s.pos[0], s.pos[1], s.pos[2]);
        Report("Teleport", text);
    }

    void Check()
    {
        Sample s;
        if (!Take(s))
        {
            g_valid = false;
            return;
        }
        const uint32_t now = Now();
        if (!g_valid || s.player != g_last.player || s.map != g_last.map || s.onTransport != g_last.onTransport ||
            !std::isfinite(s.speed) || !std::isfinite(g_last.speed))
        {
            Rebase(s, now);
            return;
        }
        if (g_pendingUntil)
        {
            if (static_cast<int32_t>(now - g_pendingUntil) >= 0 || Distance(s.pos, g_pendingPos) > 1.0f)
                g_pendingUntil = 0;   // landed (or gave up waiting)
            Rebase(s, now);
            return;
        }

        const float speed = (std::max)(s.speed, g_last.speed);
        g_windowSpeed = (std::max)(g_windowSpeed, speed);
        const uint32_t frameMs = now - g_lastTime, windowMs = now - g_windowTime;
        const float frameMoved = Distance(s.pos, g_last.pos), windowMoved = Distance(s.pos, g_windowPos);
        const float frameAllowed = kSpeedFactor * speed * static_cast<float>(frameMs) / 1000.0f + kFrameSlack;
        const float windowAllowed = kSpeedFactor * g_windowSpeed * static_cast<float>(windowMs) / 1000.0f + kWindowSlack;
        if (frameMoved > frameAllowed)
        {
            ReportJump(g_last.pos, s, frameMoved, frameMs, frameAllowed);
            Rebase(s, now);
            return;
        }
        if (windowMoved > windowAllowed)
        {
            ReportJump(g_windowPos, s, windowMoved, windowMs, windowAllowed);
            Rebase(s, now);
            return;
        }
        g_last = s;
        g_lastTime = now;
        if (windowMs >= kWindowMs)
        {
            memcpy(g_windowPos, s.pos, sizeof(g_windowPos));
            g_windowTime = now;
            g_windowSpeed = s.speed;
        }
    }

    void OnFrame()   // after 0x4F6F90
    {
        if (g_depth == 0)
            Check();
    }

    void Reset() { g_valid = false; g_pendingUntil = 0; g_depth = 0; }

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
        AscRuntime::OnEnterWorld(&Reset);
        AscRuntime::OnLeaveWorld(&Reset);
        g_installed = true;
    }

    AscBindings::Module s_module(nullptr, 0, &Init);
}

void AscMovementGuard::PacketBegin()
{
    if (g_installed && g_depth++ == 0)
        Check();   // a jump made before this packet is still ours to report
}

void AscMovementGuard::PacketEnd(int32_t opcode)
{
    if (!g_installed || g_depth == 0 || --g_depth != 0)
        return;
    Sample s;
    if (!Take(s))
    {
        g_valid = false;
        return;
    }
    const uint32_t now = Now();
    if (!g_valid || s.player != g_last.player || Distance(s.pos, g_last.pos) > 0.001f)
    {
        Rebase(s, now);   // whatever the packet did to the player is the server's doing
        return;
    }
    uint32_t wait = 0;
    switch (opcode)
    {
        case 0x3E: case 0x3F: wait = 60000; break;              // SMSG_NEW_WORLD / SMSG_TRANSFER_PENDING
        case 0xC5: case 0xC7: case 0x236: wait = 3000; break;   // MSG_MOVE_TELEPORT(_ACK) / SMSG_LOGIN_VERIFY_WORLD
        default: return;
    }
    g_pendingUntil = (now + wait) | 1;   // never 0
    memcpy(g_pendingPos, s.pos, sizeof(g_pendingPos));
}
