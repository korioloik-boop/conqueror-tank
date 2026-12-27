"""Pure offline checks of divider arithmetic and CSV summary, not UART/board tests."""
import csv
from fractions import Fraction
import importlib.util
import io
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    "uart_rate_research", Path(__file__).parents[1] / "tools/uart_rate_research.py")
research = importlib.util.module_from_spec(spec)
spec.loader.exec_module(research)


def observations(*rows):
    stream = io.StringIO(newline="")
    writer = csv.writer(stream)
    writer.writerow(research.FIELDS)
    writer.writerows(rows)
    stream.seek(0)
    return research.read_observations(stream)


def record(request_id, sent, finish, outcome="ok", reply_bytes=7, *,
           run_id="fixture", evidence="synthetic", baud=38400, scenario="idle",
           metrics=("", "", "", "")):
    return (run_id, evidence, baud, scenario, request_id, sent, finish, 23,
            reply_bytes, outcome, *metrics)


class RateMathTests(unittest.TestCase):
    def test_exact_avr_pinned_core_dividers(self):
        expected = {
            9600: (1, 207, Fraction(2_000_000, 208)),
            19200: (1, 103, Fraction(2_000_000, 104)),
            38400: (1, 51, Fraction(2_000_000, 52)),
            57600: (0, 16, Fraction(1_000_000, 17)),  # special bootloader compatibility path
            76800: (1, 25, Fraction(2_000_000, 26)),
            115200: (1, 16, Fraction(2_000_000, 17)),
            230400: (1, 8, Fraction(2_000_000, 9)),
            250000: (1, 7, Fraction(250_000)),
        }
        self.assertEqual({b: research.avr_rate(b) for b in research.BAUDS}, expected)

    def test_esp_40mhz_fractional_dividers(self):
        self.assertEqual(research.esp_rate(9600), (2, 33333, Fraction(640_000_000, 66666)))
        self.assertEqual(research.esp_rate(38400), (1, 16666, Fraction(640_000_000, 16666)))
        self.assertEqual(research.esp_rate(250000), (1, 2560, Fraction(250000)))

    def test_payload_and_empty_ring_time_not_measured(self):
        rows = {r["baud"]: r for r in research.theoretical_rows()}
        self.assertEqual(rows[9600]["nominal_bytes_per_second_per_direction"], 960)
        self.assertEqual(rows[38400]["nominal_bytes_per_second_per_direction"], 3840)
        self.assertEqual(rows[38400]["nominal_50_byte_wire_ms"], 13.021)
        self.assertEqual(rows[38400]["esp_bytes_in_12ms_ceiling"], 47)
        self.assertEqual(rows[115200]["esp_bytes_in_12ms_ceiling"], 139)
        self.assertGreater(rows[38400]["avr_ring_fill_ms_from_esp"], 12)
        self.assertLess(rows[115200]["avr_ring_fill_ms_from_esp"], 12)

    def test_unsupported_rate(self):
        for b in (0, -9600, 12345):
            with self.assertRaises(ValueError):
                research.avr_rate(b)
            with self.assertRaises(ValueError):
                research.esp_rate(b)


class SummaryTests(unittest.TestCase):
    def test_successful_fixture_and_unknown_counters(self):
        rows = observations(record("1", 0, 20, metrics=(4, 7, 0, "")),
                            record("2", 1000, 1045, metrics=(8, 2, 0, "")))
        result, = research.summarize(rows)
        self.assertEqual(result["evidence"], "synthetic")
        self.assertEqual(result["latency_ok"], {"p50_ms": 20, "p95_ms": 45, "p99_ms": 45})
        self.assertEqual(result["request_bytes"], 46)
        self.assertEqual(result["observed_request_Bps"], round(46 * 1000 / 1045, 3))
        self.assertEqual(result["uno_rx_peak_bytes"], 8)
        self.assertEqual(result["esp_rx_peak_bytes"], 7)
        self.assertEqual(result["uno_uart_errors"], 0)
        self.assertIsNone(result["esp_uart_errors"])

    def test_observed_losses_are_not_latency_samples(self):
        # CSV result fixtures only: this does not send anything to a device.
        rows = observations(record("1", 0, 10), record("2", 100, 150, "missing", 0),
                            record("3", 200, 220, "invalid", 4))
        result, = research.summarize(rows)
        self.assertEqual((result["ok"], result["missing"], result["invalid"]), (1, 1, 1))
        self.assertEqual(result["unsuccessful_pct"], 66.6667)
        self.assertEqual(result["latency_ok"], {"p50_ms": 10, "p95_ms": 10, "p99_ms": 10})
        self.assertIsNone(result["uno_rx_peak_bytes"])

    def test_all_missing_never_reports_zero_latency(self):
        result, = research.summarize(observations(record("1", 0, 100, "missing", 0)))
        self.assertIsNone(result["latency_ok"])
        self.assertEqual(result["missing"], 1)

    def test_separate_run_evidence_and_no_mixed_baud(self):
        rows = observations(record("1", 0, 1), record("1", 0, 1, run_id="separate", baud=9600))
        self.assertEqual(len(research.summarize(rows)), 2)
        with self.assertRaisesRegex(ValueError, "mixed metadata"):
            research.summarize(observations(record("1", 0, 1), record("2", 2, 3, baud=9600)))

    def test_ambiguous_intervals_and_duplicate_ids_rejected(self):
        with self.assertRaisesRegex(ValueError, "overlapping"):
            research.summarize(observations(record("1", 0, 10), record("2", 9, 20)))
        with self.assertRaisesRegex(ValueError, "duplicate request_id"):
            research.summarize(observations(record("1", 0, 1), record("1", 2, 3)))

    def test_invalid_csv_inputs_and_header_only_rejected(self):
        for row in (record("1", "nan", 1), record("1", 4, 2), record("1", 0, 1, reply_bytes=0),
                    record("1", 0, 1, metrics=(64, "", "", "")), record("1", 0, 1, evidence="guess")):
            with self.subTest(row=row), self.assertRaisesRegex(ValueError, "CSV row"):
                observations(row)
        with self.assertRaisesRegex(ValueError, "No observations"):
            observations()
        with self.assertRaisesRegex(ValueError, "unexpected CSV header"):
            research.read_observations(io.StringIO("baud,delay\n9600,5\n"))


if __name__ == "__main__":
    unittest.main()
