"""Validate the four-DJ timeout failure-report path from saved/synthetic data."""
import argparse, json, pathlib
import four_dj_failure_diagnostics as diagnostics

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--saved", type=pathlib.Path, required=True,
               help="Directory containing saved a.json ... e.json reports")
p.add_argument("--out", type=pathlib.Path, required=True)
a = p.parse_args()
saved, out = a.saved.resolve(strict=True), a.out.resolve()
out.mkdir(parents=True, exist_ok=True)

names = list("bcde")
reports = {}
for name in names:
    reports[name] = json.loads((saved / (name + ".json")).read_text(encoding="utf-8"))

samples = {}
for name in names:
    evidence = reports[name].get("transportEvidence")
    if evidence:
        samples[name] = diagnostics.unavailable(
            "stale", "saved evidence predates the join timeout; no fresh sample")
    else:
        samples[name] = diagnostics.unavailable(
            "missing", "saved report has no transportEvidence")

failure = diagnostics.build(reports, samples, "direct",
                            "replacement fourth DJ cached source recovery",
                            "Timed out: replacement fourth DJ cached source recovery")
assert failure["routeStatus"]["b"]["transportPath"] == "direct"
assert failure["routeStatus"]["d"]["transportPath"] == "direct"
assert failure["routeStatus"]["c"]["transportPath"] == "mixed"
assert failure["routeStatus"]["e"]["transportPath"] == "mixed"
assert all(row["clockSettled"] for row in failure["routeStatus"].values())
assert all(row["decksReady"] and row["decksPlaying"]
           for row in failure["routeStatus"].values())
assert failure["carrierStatus"]["b"]["status"] == "stale"
assert failure["carrierStatus"]["e"]["status"] == "missing"
for row in failure["carrierStatus"].values():
    assert row["bulk"] is None and row["fallback"] is None, row
assert failure["clients"]["c"]["lastEvidence"]["directSetup"]["links"], "directSetup lost"
assert failure["clients"]["e"]["lastEvidence"] is None

stale = diagnostics.classify_sample(True, False, None, "direct")
missing = diagnostics.classify_sample(False, False, None, "direct")
no_sample = diagnostics.classify_sample(True, True, None, "direct")
reset = diagnostics.classify_sample(
    True, True, {"path": "direct", "bulk": {"directBytes": 3, "relayBytes": 0}},
    "direct", {"directBytes": 100, "relayBytes": 12})
clean = diagnostics.fresh_sample(
    {"path": "direct", "bulk": {"directBytes": 103, "relayBytes": 12}}, "direct",
    {"directBytes": 100, "relayBytes": 12})
fallback = diagnostics.fresh_sample(
    {"path": "mixed", "bulk": {"directBytes": 103, "relayBytes": 15}}, "direct",
    {"directBytes": 100, "relayBytes": 12})
relay = diagnostics.fresh_sample(
    {"path": "relay", "bulk": {"directBytes": 0, "relayBytes": 103}}, "relay",
    {"directBytes": 0, "relayBytes": 100})
decreased_direct = diagnostics.counter_delta(
    {"directBytes": 100, "relayBytes": 12}, {"directBytes": 3, "relayBytes": 0},
    "direct")
decreased_relay = diagnostics.counter_delta(
    {"directBytes": 100, "relayBytes": 12}, {"directBytes": 3, "relayBytes": 0},
    "relay")
malformed_missing = diagnostics.counter_delta(
    {"directBytes": 100, "relayBytes": 12}, {"directBytes": 3}, "direct")
malformed_type = diagnostics.counter_delta(
    {"directBytes": 100, "relayBytes": 12}, {"directBytes": "3", "relayBytes": 0},
    "direct")
malformed_negative = diagnostics.counter_delta(
    {"directBytes": 100, "relayBytes": 12}, {"directBytes": -1, "relayBytes": 0},
    "direct")
assert stale["status"] == "stale" and stale["bulk"] is None and stale["fallback"] is None
assert missing["status"] == "missing" and missing["bulk"] is None and missing["fallback"] is None
assert no_sample["status"] == "no-sample" and no_sample["bulk"] is None and no_sample["fallback"] is None
assert reset["status"] == "reset" and reset["fallback"] is None
assert reset["bulk"] == {"directBytes": 3, "relayBytes": 0}, reset
assert clean["status"] == "fresh" and clean["fallback"] is False
assert fallback["status"] == "fresh" and fallback["fallback"] is True
assert relay["status"] == "fresh" and relay["fallback"] is False
for row in (decreased_direct, decreased_relay):
    assert row["status"] == "decreased" and row["fallback"] is None, row
    assert row["requiredDelta"] is None and row["otherDelta"] is None, row
for row in (malformed_missing, malformed_type, malformed_negative):
    assert row["status"] == "malformed" and row["fallback"] is None, row
    assert row["requiredDelta"] is None and row["otherDelta"] is None, row

synthetic = diagnostics.build(
    {"x": reports["c"]},
    {"x": diagnostics.classify_sample(True, True, None, "direct")},
    "direct", "synthetic no-sample", "synthetic")
assert synthetic["carrierStatus"]["x"]["status"] == "no-sample"
assert synthetic["carrierStatus"]["x"]["bulk"] is None

result = {"status": "PASS",
          "saved": str(saved),
          "savedRoutes": {name: failure["routeStatus"][name]["transportPath"]
                          for name in names},
          "savedCarrierStatus": {name: failure["carrierStatus"][name]["status"]
                                 for name in names},
          "savedDirectSetupLinks": len(failure["clients"]["c"]["lastEvidence"]["directSetup"]["links"]),
          "syntheticStatuses": {"stale": stale["status"], "missing": missing["status"],
                                "noSample": no_sample["status"], "reset": reset["status"],
                                "cleanFallback": clean["fallback"],
                                "observedFallback": fallback["fallback"],
                                "relayFallback": relay["fallback"],
                                "directDecrease": decreased_direct["status"],
                                "relayDecrease": decreased_relay["status"],
                                "malformedMissing": malformed_missing["status"],
                                "malformedType": malformed_type["status"],
                                "malformedNegative": malformed_negative["status"]},
          "failureReport": failure}
(out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
print(json.dumps({k: result[k] for k in ("status", "savedRoutes", "savedCarrierStatus",
                                         "syntheticStatuses")}, indent=2))
