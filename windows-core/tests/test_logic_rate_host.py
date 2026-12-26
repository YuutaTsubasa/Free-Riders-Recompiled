"""Host wiring checks complement the headless input, queue, and clock fixtures."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]


class LogicRateHostTest(unittest.TestCase):
    def test_interpolation_uses_the_queued_effective_rate(self):
        source = (ROOT / 'src/live/backend.cpp').read_text()
        self.assertNotIn('if(requested_logic_rate()>1)options_.interp=0;', source)
        self.assertIn('drawn_, logic_rate());', source)
        consumer = source.split('case live::Op::end_frame:', 1)[1].split('case live::Op::resize:', 1)[0]
        self.assertLess(consumer.index('device.interp_enable(!(command.flags&16));'),
                        consumer.index('device.end_frame('))

    def test_completion_requirement_is_checked_before_boot(self):
        source = (ROOT / 'src/main.cpp').read_text()
        self.assertIn('core::scheduler_options().completion,(telemetry && *telemetry) || !trace.path.empty()', source)
        self.assertLess(source.index('core::validate_logic_rate_configuration('),
                        source.index('core::initialize_host_scheduler();'))
        self.assertLess(source.index('core::validate_logic_rate_configuration('),
                        source.index('GuestMemory memory;'))
        self.assertLess(source.index('core::validate_logic_rate_configuration('),
                        source.index('core::logic_trace::initialize();'))
        self.assertLess(source.index('core::logic_trace::initialize();'),
                        source.index('core::initialize_host_scheduler();'))

    def test_finish_is_written_at_completion_before_stopping(self):
        graphics = (ROOT / 'src/graphics_hooks.cpp').read_text()
        self.assertIn('!core::race_telemetry_enabled()) throw std::runtime_error("race-window-interrupted")', graphics)
        runtime = (ROOT / 'src/runtime.cpp').read_text()
        writer = runtime.split('static void observe_logic_telemetry(', 1)[1].split('static bool readable(', 1)[0]
        written = writer.index('write_race_telemetry(out,p,sample')
        decision = writer.index('race_telemetry_stop(p,sample)')
        flushed = writer.index('out.flush();', decision)
        stopped = writer.index('throw std::runtime_error(reason)')
        self.assertLess(written, decision)
        self.assertLess(decision, flushed)
        self.assertLess(flushed, stopped)
        self.assertIn('#ifdef CORE_IMPORT_METRICS\n    if (race_measurement_mode())', writer)
        clock = (ROOT / 'src/logic_rate.cpp').read_text().split('void logic_rate_clock(', 1)[1]
        self.assertLess(clock.index('race_step_completed();'), clock.index('epoch.publish('))


if __name__ == '__main__':
    unittest.main()
