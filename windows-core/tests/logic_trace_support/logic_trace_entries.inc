PPC_FUNC(logic_trace_test_original);
PPC_FUNC(logic_trace_test_traced);
static const core::logic_trace::Redirect logic_trace_entries[] = {
    {1,reinterpret_cast<void*>(logic_trace_test_original),reinterpret_cast<void*>(logic_trace_test_traced)}
};
