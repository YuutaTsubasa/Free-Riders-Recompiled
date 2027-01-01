// SPDX-License-Identifier: GPL-3.0-or-later
#include "guest_xma.h"
#include <cstdlib>
#include <stdexcept>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
int main() try {
    _putenv_s("CORE_XMA_LOG","");
    _putenv_s("CORE_XMA_STUB","");
    CHECK(core::xma_stub_enabled());
    // Logging off: counted but never logged.
    CHECK(core::xma_create_context(0x1000,0x82712A44)==core::xma_no_context && int32_t(core::xma_no_context)<0);
    core::xma_release_context(0x2000,0x82712B3C);
    CHECK(core::xma_counts().logged_lines==0 && core::xma_counts().create==1 && core::xma_counts().release==1);
    _putenv_s("CORE_XMA_LOG","1");
    for (unsigned i=0;i<5;++i) core::xma_create_context(0x1000,0x82712A44);
    core::xma_create_context(0x1000,0x82713000);
    for (unsigned i=0;i<3;++i) core::xma_release_context(0x2000,0x82712B3C);
    CHECK(core::xma_counts().logged_lines==3); // create@A, create@B, release@C: once per site
    CHECK(core::xma_mm_get_physical_address(0xE0001000,0x82712A7C)==0x00001000);
    CHECK(core::xma_mm_get_physical_address(0xE0001000,0x82712A7C)==0x00001000);
    CHECK(core::xma_mm_get_physical_address(0xA0123450,0x82712A9C)==0x00123450);
    CHECK(core::xma_mm_get_physical_address(0x40000000,0x82712A9C)==0x00000000);
    CHECK(core::xma_physical_address(0xC0ABCDEF)==0x00ABCDEF);
    CHECK(core::xma_counts().logged_lines==5);
    CHECK(core::xma_mm_map_io_space(2,0x1000,64,1028,0x82712A90)==0);
    CHECK(core::xma_counts().logged_lines==6 && core::xma_counts().map_io==1);
    CHECK(core::xma_counts().create==7 && core::xma_counts().create_failed==7 && core::xma_counts().physical==4);
    core::report_xma();
    _putenv_s("CORE_XMA_STUB","0"); CHECK(!core::xma_stub_enabled());
    _putenv_s("CORE_XMA_STUB","1"); CHECK(core::xma_stub_enabled());
    return 0;
} catch (const std::exception& e) { fputs(e.what(),stderr); return 1; }
