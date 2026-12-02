#include "guest_memory.h"
#include <Windows.h>
#include <algorithm>
#include <barrier>
#include <iostream>
#include <stdexcept>
#include <thread>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

// Call only with stable mappings: the lookup intentionally does not pin their lifetime.
static void check_os(const GuestMemory& memory, uint32_t address, uint64_t length) {
    uint64_t bytes=0;
    const uint64_t end=uint64_t(address)+length;
    for (uint64_t cursor=address;cursor<end;) {
        MEMORY_BASIC_INFORMATION info{};
        CHECK(VirtualQuery(memory.base()+cursor,&info,sizeof(info)));
        const auto next=std::min(end,(cursor/GuestMemory::page_size+1)*GuestMemory::page_size);
        CHECK(memory.is_committed(uint32_t(cursor),next-cursor)==(info.State==MEM_COMMIT));
        if (info.State==MEM_COMMIT) bytes+=next-cursor;
        cursor=next;
    }
    CHECK(memory.committed_bytes(address,length)==bytes);
    CHECK(memory.is_committed(address,length)==(bytes==length));
}

int main() {
    GuestMemory memory;
    check_os(memory,0,GuestMemory::size);
    const auto reserved=memory.allocate_virtual(3*4096,false,false);
    CHECK(memory.protection(reserved)==4);
    check_os(memory,reserved,3*4096);
    CHECK(memory.commit_virtual(reserved+4096,1));
    CHECK(!memory.is_committed(reserved+4095,2));
    check_os(memory,reserved+1,3*4096-2);
    CHECK(memory.committed_bytes(reserved+4097,4094)==4094);
    memory.set_protection(reserved,3*4096,2);
    CHECK(!memory.is_committed(reserved,1) && memory.protection(reserved)==2);
    CHECK(memory.is_committed(reserved+4096,4096) && memory.protection(reserved+4096)==2);
    memory.commit(reserved+4097,1);
    CHECK(memory.protection(reserved+4096)==2);
    CHECK(memory.decommit_virtual(reserved+4096,4096));
    CHECK(memory.decommit_virtual(reserved+4096,4096));
    CHECK(memory.protection(reserved+4096)==2);
    check_os(memory,reserved,3*4096);
    CHECK(memory.commit_virtual(reserved+4096,4096));
    CHECK(memory.protection(reserved+4096)==2);
    CHECK(memory.decommit_virtual(reserved,3*4096,true));
    CHECK(memory.protection(reserved)==0 && memory.protection(reserved+4096)==0);
    CHECK(memory.allocate_virtual(3*4096,false,false)==reserved);
    check_os(memory,reserved,3*4096);
    CHECK(memory.commit_virtual(reserved,3*4096));

    const auto large=memory.allocate_virtual(131072,true,false);
    CHECK(!memory.commit_virtual(large+4096,1));
    CHECK(memory.commit_virtual(large+65536,1));
    CHECK(!memory.is_committed(large,1) && memory.is_committed(large+65536,65536));
    check_os(memory,large+1,131070);
    for (const auto protection:{4u,0x204u,0x404u}) {
        const auto physical=memory.allocate_physical(4097,65536,protection);
        memory.commit(physical,4097);
        CHECK(memory.protection(physical)==protection && memory.protection(physical+8191)==protection);
        check_os(memory,physical,8193);
    }
    memory.commit(0x82000001,4096);
    memory.set_protection(0x82000000,8192,2);
    memory.commit(0x82000000,8192);
    CHECK(memory.protection(0x82000000)==2 && memory.protection(0x82001fff)==2);
    check_os(memory,0x81ffffff,8194);
    memory.commit(0xffffffff,1);
    CHECK(memory.is_committed(0xfffff000,4096));
    check_os(memory,0xffffefff,4097);
    for (const auto address:{0u,4095u,0xffffffffu}) {
        memory.commit(address,0);
        memory.set_protection(address,0,2);
        check_os(memory,address,0);
    }
    CHECK(!memory.is_committed(0xffffffff,2) && !memory.is_committed(1,GuestMemory::size));
    bool rejected=false;
    try { memory.commit(0xffffffff,2); } catch (const std::out_of_range&) { rejected=true; }
    CHECK(rejected);
    rejected=false;
    try { memory.committed_bytes(0xffffffff,2); } catch (const std::out_of_range&) { rejected=true; }
    CHECK(rejected);
    rejected=false;
    try { memory.set_protection(reserved,4096,0x80000004); } catch (const std::invalid_argument&) { rejected=true; }
    CHECK(rejected && memory.protection(reserved)==4);

    for (const bool io:{false,true}) for (const bool release:{false,true}) {
        auto pin=memory.pin_file_outputs(io ? reserved : large+65536,4,io ? large+65536 : reserved);
        rejected=false;
        try { memory.decommit_virtual(large,131072,release); } catch (const std::runtime_error&) { rejected=true; }
        CHECK(rejected && memory.virtual_region_size(large)==131072);
        check_os(memory,large,131072);
    }
    std::barrier start(3);
    std::thread mapper([&] {
        start.arrive_and_wait();
        for (unsigned i=0;i<1000;++i) {
            memory.commit(reserved,4096);
            memory.set_protection(reserved,4096,2);
        }
    });
    std::thread freer([&] {
        start.arrive_and_wait();
        for (unsigned i=0;i<1000;++i) {
            CHECK(memory.decommit_virtual(reserved,4096));
            memory.set_protection(reserved,4096,4);
        }
    });
    start.arrive_and_wait(); mapper.join(); freer.join();
    check_os(memory,reserved,3*4096);

    // Force native failures without memory pressure; restore the untouched reservation before destruction.
    GuestMemory failed;
    const auto unbacked=failed.allocate_virtual(4096,false,false);
    CHECK(VirtualFree(failed.base(),0,MEM_RELEASE));
    rejected=false;
    try { failed.commit(unbacked,4096); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && failed.protection(unbacked)==4 && !failed.is_committed(unbacked,4096));
    rejected=false;
    try { failed.allocate_virtual(4096,false); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && failed.reserved_virtual_bytes()==4096 && failed.protection(unbacked+4096)==0);
    rejected=false;
    try { failed.decommit_virtual(unbacked,4096,true); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && failed.virtual_region_size(unbacked)==4096 && failed.protection(unbacked)==4);
    check_os(failed,unbacked,8192);
    CHECK(VirtualAlloc(failed.base(),GuestMemory::size,MEM_RESERVE,PAGE_READWRITE)==failed.base());
    std::cout << "commit table / logical protections / OS comparison checks passed\n";
}
