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

stale = diagnostics.classify_sample(True, False, None, "direct")
missing = diagnostics.classify_sample(False, False, None, "direct")
reset = diagnostics.classify_sample(True, True, None, "direct")
clean = diagnostics.fresh_sample(
    {"path": "direct", "bulk": {"directBytes": 300, "relayBytes": 0}}, "direct")
fallback = diagnostics.fresh_sample(
    {"path": "mixed", "bulk": {"directBytes": 300, "relayBytes": 40}}, "direct")
relay = diagnostics.fresh_sample(
    {"path": "relay", "bulk": {"directBytes": 0, "relayBytes": 340}}, "relay")
assert stale["status"] == "stale" and stale["bulk"] is None and stale["fallback"] is None
assert missing["status"] == "missing" and missing["bulk"] is None and missing["fallback"] is None
assert reset["status"] == "reset" and reset["bulk"] is None and reset["fallback"] is None
assert clean["status"] == "fresh" and clean["fallback"] is False
assert fallback["status"] == "fresh" and fallback["fallback"] is True
assert relay["status"] == "fresh" and relay["fallback"] is None

synthetic = diagnostics.build(
    {"x": reports["c"]},
    {"x": diagnostics.classify_sample(True, True, None, "direct")},
    "direct", "synthetic reset", "synthetic")
assert synthetic["carrierStatus"]["x"]["status"] == "reset"
assert synthetic["carrierStatus"]["x"]["bulk"] is None

result = {"status": "PASS",
          "saved": str(saved),
          "savedRoutes": {name: failure["routeStatus"][name]["transportPath"]
                          for name in names},
          "savedCarrierStatus": {name: failure["carrierStatus"][name]["status"]
                                 for name in names},
          "syntheticStatuses": {"stale": stale["status"], "missing": missing["status"],
                                "reset": reset["status"], "cleanFallback": clean["fallback"],
                                "observedFallback": fallback["fallback"],
                                "relayFallback": relay["fallback"]},
          "failureReport": failure}
(out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
print(json.dumps({k: result[k] for k in ("status", "savedRoutes", "savedCarrierStatus",
                                         "syntheticStatuses")}, indent=2))
