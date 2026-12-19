// SPDX-License-Identifier: GPL-3.0-only
#include "../../../iNT/third_party/idroid/kernel/commpage.h"
#include <cassert>

namespace vm = idroid::vm;
namespace comm = idroid::commpage;

static_assert(vm::kPage == 16384 && vm::kGuestLo == 0x100000000);
static_assert(vm::kSharedRegionBase == 0x180000000);
static_assert(vm::kCommpageRo == 0xFFFFF4000 && vm::kCommpage == 0xFFFFFC000);
static_assert(vm::kNestingStart == 0xFC0000000 && vm::kNestingEnd == 0x1000000000);
static_assert(comm::kFrequency == 24000000);
static_assert(comm::kTimebaseNumer == 125 && comm::kTimebaseDenom == 3);
static_assert(wsapple::abi::svc_instruction == 0xd4001001);
static_assert(wsapple::abi::trap_class(uint32_t(-28)) == wsapple::abi::TRAP_MACH);
static_assert(wsapple::abi::trap_class(4) == wsapple::abi::TRAP_BSD);
static_assert(wsapple::abi::trap_class(0x80000000) == wsapple::abi::TRAP_MACHINE);
static_assert(wsapple::abi::trap_class(uint32_t(-3)) == wsapple::abi::TRAP_TIME);
static_assert(wsapple::abi::valid_pages(vm::kGuestLo, vm::kPage, vm::kSharedRegionBase, 1, 3));
static_assert(!wsapple::abi::valid_pages(vm::kGuestLo, vm::kPage, vm::kSharedRegionBase, 3, 1));

int main() {
    const auto page = comm::page(false, 1ull << 32, false, false);
    assert(page.size() == vm::kPage);
    assert(page[0x1e] == 3 && page[0x1f] == 0);
    assert(page[0x24] == 14 && page[0x25] == 14 && page[0x37] == 14);
    assert(page[0x26] == 64 && page[0x27] == 0);
    // iNT still routes time reads through traps and leaves the static boot field empty.
    assert(page[0x90] == 0 && page[0x91] == 0);
    for (size_t i = 0xa0; i < 0xa8; ++i) assert(page[i] == 0);
}
