#pragma once
#include <cstdint>

// Not in the genuine DLL. The packet dispatch (CNetClient.cpp, ProcessMessageDetour) brackets every
// received packet with these so a position change made while the client processes a server packet is
// taken as server-issued (teleport, spline, transport, new world) instead of reported.
namespace AscMovementGuard
{
    void PacketBegin();
    void PacketEnd(int32_t opcode);
}
