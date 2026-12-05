#pragma once

#include <cstddef>
#include <cstdint>

namespace stone::windows {
inline constexpr size_t AndroidInterfaceNameSize = 16; // Bionic IF_NAMESIZE includes the terminator.

struct AndroidIfaddrs {
    AndroidIfaddrs* next;
    char* name;
    unsigned flags;
    void* address;
    void* netmask;
    void* broadcast;
    void* data;
};

static_assert(sizeof(AndroidIfaddrs) == 56 && offsetof(AndroidIfaddrs, address) == 24);
int AndroidGetIfAddrs(AndroidIfaddrs** output, bool arm64);
void AndroidFreeIfAddrs(AndroidIfaddrs* head, bool arm64);
char* AndroidInterfaceName(unsigned index, char* name);
unsigned AndroidInterfaceIndex(const char* name);
bool AndroidInterfaceIoctl(unsigned long request, void* argument, int& result);
}
