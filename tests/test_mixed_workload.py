"""Normal offline mixed-workload report, including sample accounting."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from mixed_workload import generate, percentile_summary, stage_summary  # noqa: E402


def test_percentiles_are_nearest_rank_and_missing_is_not_zero():
    assert percentile_summary([]) == dict(samples=0, p50=None, p95=None, p99=None, max=None)
    assert percentile_summary([1, 2, 3, 4, 100]) == dict(samples=5, p50=3, p95=100, p99=100, max=100)
    assert all(x["samples"] == 0 and x["p95"] is None for x in stage_summary([]).values())


def test_normal_mixed_workload_uses_production_policy_and_reports_model():
    report = generate()
    assert report["classification"] == "synthetic_normal_workload_model_only"
    assert report["assumptions"]["uart_baud_8n1"] == 9600
    by_name = {m["profile"]: m for m in report["profiles"]}
    assert set(by_name) == {"occasional_inputs", "sustained_inputs"}
    for profile in by_name.values():
        d, n, v, counts = (profile[k] for k in ("dispatcher", "network", "video", "counts"))
        assert d["accepted"] == d["written"] + d["superseded"] + d["cancelled"] + d["expired"] + d["pending"]
        assert d["pending"] == n["depth"] == 0
        assert 0 < d["high_water"] <= 10 and 0 < n["high_water"] <= 12
        assert n["status_full"] == n["failed"] == 0
        assert v["captured"] == v["sent"] == 120
        assert counts["offered"] == counts["admission_status_received"]
        assert counts["reply_expected_after_handoff"] == counts["reply_received"]
        assert counts["range_render_opportunities"] > 0
        lat = profile["latency_ms"]
        assert lat["dispatcher_queue_wait"]["samples"] == d["written"]
        assert lat["request_to_browser_reply"]["samples"] == counts["reply_received"]
        assert lat["request_to_range_render_opportunity"]["samples"] == counts["range_render_opportunities"]
        assert lat["request_to_admission_decision"]["p99"] == report["assumptions"]["browser_to_esp_ms"]
        assert profile["by_kind"]["renewal"]["latency_ms"]["request_to_browser_reply"]["samples"] == 0
        assert profile["by_kind"]["drive"]["latency_ms"]["request_to_range_render_opportunity"]["samples"] == 0
        for stage in lat.values():
            if stage["samples"]:
                assert 0 <= stage["p50"] <= stage["p95"] <= stage["p99"] <= stage["max"]
            else:
                assert stage["p99"] is None
    heavy, light = by_name["sustained_inputs"], by_name["occasional_inputs"]
    assert heavy["counts"]["offered"] > light["counts"]["offered"]
    assert heavy["dispatcher"]["superseded"] > 0
    assert heavy["latency_ms"]["dispatcher_queue_wait"]["p95"] > light["latency_ms"]["dispatcher_queue_wait"]["p95"]


def test_read_only_observation_script():
    import subprocess
    subprocess.run(["node", "tests/observe_workload.js"], cwd=Path(__file__).resolve().parents[1], check=True, timeout=15)
