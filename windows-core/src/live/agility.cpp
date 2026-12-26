// SPDX-License-Identifier: GPL-3.0-or-later
// Linked into executables only when CORE_D3D12_AGILITY is ON.
extern "C" {
__declspec(dllexport) extern const unsigned int D3D12SDKVersion=CORE_D3D12_SDK_VERSION;
__declspec(dllexport) extern const char* D3D12SDKPath=CORE_D3D12_SDK_PATH;
}
