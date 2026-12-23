"""PC-only tests of the evidence tools with synthetic messages."""

import types

import command_trials
import pytest
from conftest import SECRETS
from run_30min import summarize

import config
from live import NoRealData, require_board


def message(t, seq, boot=1, up=None, **extra):
    return {"t": t, "kind": "telemetry", "retained": False,
            "data": {"boot": boot, "seq": seq, "up_s": up if up is not None else seq * 5, "faults": 0, **extra}}


def test_summary_counts_gaps_and_resets():
    records = [message(0, 1), message(5, 2), message(20, 5), message(25, 5), message(40, 2, boot=2)]
    s = summarize(records, 1800, 1800)
    assert (s["telemetry_received"], s["telemetry_missing"], s["telemetry_repeated"]) == (4, 3, 1)
    assert s["telemetry_expected_by_seq"] == 7 and len(s["resets"]) == 1 and s["gaps"][0]["seq_missing"] == [3, 4]


def test_short_and_simulated_runs_are_labelled():
    assert "SHORT RUN" in summarize([message(0, 1), message(5, 2)], 1800, 60)["result"]
    assert "SHORT RUN" in summarize([message(0, 1), message(5, 2)], 60, 60)["result"]
    assert "SIMULATED" in summarize([message(0, 1), message(5, 2, simulated=True)], 1800, 1800)["label"]
    with pytest.raises(SystemExit):
        summarize([message(0, 1)], 1800, 1800)


def fake_link(device, bucket, connected):
    import threading

    return types.SimpleNamespace(settings=config.Settings(secrets=SECRETS, device_id=device, bucket=bucket),
                                 connected=connected, lock=threading.Lock(), telemetry=None, telemetry_at=None)


def test_tools_refuse_without_the_real_board():
    with pytest.raises(NoRealData, match="simulated"):
        require_board(fake_link(config.SIM_DEVICE, config.TEST_BUCKET, True))
    with pytest.raises(NoRealData, match="broker"):
        require_board(fake_link(config.REAL_DEVICE, config.REAL_BUCKET, False))
    with pytest.raises(NoRealData, match="only 0"):
        require_board(fake_link(config.REAL_DEVICE, config.REAL_BUCKET, True), 0.2)
    marked = fake_link(config.REAL_DEVICE, config.REAL_BUCKET, True)
    marked.telemetry, marked.telemetry_at = {"simulated": True}, 1.0
    with pytest.raises(NoRealData, match="marked"):
        require_board(marked, 0.2)


def test_trials_without_answers_are_not_reported():
    with pytest.raises(NoRealData):
        command_trials.summarize([{"response_ms": None, "accepted": None, "actual_is_requested": False}])
    s = command_trials.summarize([{"response_ms": x, "accepted": True, "actual_is_requested": True} for x in (30, 10, 20)])
    assert s["response_ms"] == {"min": 10, "median": 20, "max": 30}
