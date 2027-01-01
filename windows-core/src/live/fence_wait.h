// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Windows.h>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace core::live {
template<class Fence,class Wait> void wait_for_fence(Fence* fence,uint64_t value,HANDLE event,Wait wait) {
    if(fence->GetCompletedValue()>=value)return;
    const auto result=fence->SetEventOnCompletion(value,event);
    if(FAILED(result))throw std::runtime_error("live D3D12 HRESULT "+std::to_string(uint32_t(result)));
    // The shared event can still signal an older fence; only the completed value permits reuse.
    while(fence->GetCompletedValue()<value)wait(event);
}
}
