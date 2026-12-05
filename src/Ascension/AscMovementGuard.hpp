#pragma once
#include <cstdint>

// Not in the genuine DLL. The client moves the player only while it processes a received packet
// (CNetClient.cpp, ProcessMessageDetour) and in its per-frame movement step (0x6F1490, AscMovementForce's
// Hook6F1490). Both bracket that work with these; a position change outside them is a tamper.
namespace AscMovementGuard
{
    void Begin();
    void End(int32_t opcode);   // the packet's opcode, or -1 for the movement step
}
