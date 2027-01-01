// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "capture/recorder.h"
inline void capture_dirty_word(GuestMemory& memory,uint32_t device,uint32_t address) {
    if(address<device || uint64_t(address)>=uint64_t(device)+core::capture::device_size)return;
    const auto offset=address-device;
    unsigned mask=5,bit=0;
    if(offset>=1920 && offset<10112){mask=offset<6016?0:1;bit=63-(offset-(mask?6016:1920))/64;}
    else if(offset>=1152 && offset<1920){mask=3;bit=31-(offset-1152)/24;}
    else if(offset>=10112 && offset<10272){mask=4;bit=56;}
    else if(offset>=10272 && offset<10368){mask=4;bit=54-(offset-10272)/16;}
    else if(offset>=10680 && offset<10832){mask=4;bit=37-(offset-10680)/4;}
    else if(offset>=10832 && offset<10864){mask=4;bit=45-(offset-10832)/4;}
    else if(offset>=10596 && offset<10680){mask=3;bit=54-(offset-10596)/4;}
    else if(offset==11992){mask=2;bit=19;}
    else for(unsigned i=0;i<64;++i)if(core::capture::render_offset(i)==int(offset)){mask=2;bit=i;break;}
    if(mask==5)return;
    uint64_t dirty;memory.read(device+mask*8,&dirty,8);dirty=__builtin_bswap64(__builtin_bswap64(dirty)|(UINT64_C(1)<<bit));memory.write(device+mask*8,&dirty,8);
}
