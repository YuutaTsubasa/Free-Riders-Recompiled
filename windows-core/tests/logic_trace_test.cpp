// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic_trace.h"
#include "logic_trace_redirect.h"
#include <cassert>

__declspec(noinline) int trace_original(volatile int* value) {
    volatile int stack[16]{};
    stack[*value&15]=*value+1;
    return stack[*value&15];
}
__declspec(noinline) int trace_replacement(volatile int* value) {
    volatile int stack[16]{};
    stack[*value&15]=*value+7;
    return stack[*value&15];
}
__declspec(noinline) int trace_alias_replacement(volatile int* value) {
    volatile int stack[16]{};
    stack[*value&15]=*value+11;
    return stack[*value&15];
}

template<class F> bool rejects(F f) { try { f(); } catch(const std::runtime_error&) { return true; } return false; }
int main() {
    using namespace core::logic_trace;
    assert(parse("").path.empty() && parse("0").path.empty());
    const auto c=parse("file=trace.csv;speed=50;windows=6.25-7.15,43.3-44,61.9-62.4");
    assert(c.path=="trace.csv" && c.speed==50 && c.contains(6.25) && c.contains(7.15) && !c.contains(7.151));
    assert(parse("file=A:\\trace.csv;windows=0-1").speed==50);
    for (const auto* text:{"1","file=x","windows=0-1","file=x;windows=1-0","file=x;windows=0-1,1-2",
         "file=x;speed=nan;windows=0-1","file=x;speed=-1;windows=0-1","file=x;windows=0-1,",
         "file=x;windows=0-1;","file=x;file=y;windows=0-1","file=x;windows=0-1;unknown=1"})
        assert(rejects([&] { parse(text); }));
    volatile int value=3;
    int (*volatile call)(volatile int*)=trace_original;
    assert(call(&value)==4);
    const Redirect good{1,reinterpret_cast<void*>(trace_original),reinterpret_cast<void*>(trace_replacement)};
    const Redirect invalid{2,nullptr,reinterpret_cast<void*>(trace_replacement)};
    const Redirect batch[]={good,invalid};
    assert(rejects([&]{ install_redirects(batch); }));
    assert(call(&value)==4); // Failed validation must leave earlier entries untouched.
    const Redirect duplicate[]={good,good};
    assert(rejects([&]{ install_redirects(duplicate); }));
    assert(call(&value)==4);
    const Redirect overlap[]={good,{3,reinterpret_cast<char*>(good.original)+1,good.traced}};
    assert(rejects([&]{ install_redirects(overlap); }));
    assert(call(&value)==4);
    const Redirect aliases[]={good,{3,good.original,reinterpret_cast<void*>(trace_alias_replacement)}};
    install_redirects(aliases);
    assert(call(&value)==10); // Exact-address alias keeps the first patch, not the second replacement.
    assert(rejects([&]{ install_redirects(std::span(&good,1)); }));
    assert(call(&value)==10);
}
