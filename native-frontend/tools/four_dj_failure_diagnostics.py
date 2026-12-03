"""Failure-report helpers for the four-DJ acceptance timeout path.

Pure builders only: the acceptance harness supplies saved or freshly sampled
reports, and this module keeps route status separate from bulk counters.
"""


def invalid_sample(status, detail="", bulk=None, path=None, links=None, direct_setup=None):
    return {"status": status, "bulk": bulk, "path": path, "links": links,
            "directSetup": direct_setup, "otherCarrierBytes": None,
            "fallback": None, "detail": detail}


def unavailable(status, detail=""):
    return invalid_sample(status, detail)


def parse_bulk(value):
    if not isinstance(value, dict):
        return None
    direct, relay = value.get("directBytes"), value.get("relayBytes")
    for number in (direct, relay):
        if not isinstance(number, int) or isinstance(number, bool) or number < 0:
            return None
    return {"directBytes": direct, "relayBytes": relay}


def counter_delta(before_bulk, after_bulk, expected_path):
    before = {"directBytes": 0, "relayBytes": 0} if before_bulk is None else parse_bulk(before_bulk)
    after = parse_bulk(after_bulk)
    if after is None:
        return {"status": "malformed", "bulk": after_bulk if isinstance(after_bulk, dict) else None,
                "requiredDelta": None, "otherDelta": None, "fallback": None,
                "detail": "malformed bulk counters"}
    if before is None:
        return {"status": "malformed", "bulk": after,
                "requiredDelta": None, "otherDelta": None, "fallback": None,
                "detail": "prior bulk counters are malformed"}
    if after["directBytes"] < before["directBytes"] or after["relayBytes"] < before["relayBytes"]:
        return {"status": "decreased", "bulk": after,
                "requiredDelta": None, "otherDelta": None, "fallback": None,
                "detail": "counters decreased or reset"}
    required = "directBytes" if expected_path == "direct" else "relayBytes"
    other = "relayBytes" if expected_path == "direct" else "directBytes"
    required_delta = after[required] - before[required]
    other_delta = after[other] - before[other]
    return {"status": "ok", "bulk": after, "requiredDelta": required_delta,
            "otherDelta": other_delta, "fallback": other_delta > 0,
            "detail": ""}


def fresh_sample(evidence, expected_path, before_bulk=None):
    if not isinstance(evidence, dict):
        return unavailable("missing", "no transport evidence")
    comparison = counter_delta(before_bulk, evidence.get("bulk"), expected_path)
    if comparison["status"] == "decreased":
        return invalid_sample("reset", "returned counters decreased or reset",
                              comparison["bulk"], evidence.get("path"),
                              evidence.get("links"), evidence.get("directSetup"))
    if comparison["status"] != "ok":
        return invalid_sample("malformed", comparison["detail"],
                              comparison["bulk"], evidence.get("path"),
                              evidence.get("links"), evidence.get("directSetup"))
    return {"status": "fresh", "bulk": comparison["bulk"],
            "path": evidence.get("path"), "links": evidence.get("links"),
            "directSetup": evidence.get("directSetup"),
            "otherCarrierBytes": comparison["otherDelta"],
            "fallback": comparison["fallback"], "detail": ""}


def classify_sample(before_present, processed, evidence, expected_path, before_bulk=None):
    if not processed:
        return unavailable("stale" if before_present else "missing",
                           "transport-evidence request was not acknowledged")
    if not evidence:
        return unavailable("no-sample", "request acknowledged; no sample returned")
    return fresh_sample(evidence, expected_path, before_bulk)


def _snapshot(report):
    if not isinstance(report, dict):
        return {"report": "missing", "route": None, "clock": None,
                "decks": None, "lastEvidence": None}
    session = report.get("session")
    session = session if isinstance(session, dict) else {}
    evidence = report.get("transportEvidence")
    evidence = evidence if isinstance(evidence, dict) else None
    names = session.get("names") if isinstance(session.get("names"), dict) else {}
    decks = []
    for index, deck in enumerate(report.get("decks") or []):
        decks.append({"index": index, "ready": deck.get("ready"),
                      "nativePlaying": deck.get("nativePlaying"),
                      "analysisInFlight": deck.get("analysisInFlight"),
                      "prepared": deck.get("prepared"),
                      "identity": deck.get("identity")})
    route = {"transportPath": session.get("transportPath"),
             "phase": session.get("phase"),
             "compatiblePeers": session.get("compatiblePeers"),
             "peers": session.get("peers"),
             "peer": session.get("peer"),
             "authority": session.get("authority"),
             "peerIds": list(names.keys()),
             "peerNames": names}
    clock = {"clockSettled": session.get("clockSettled"),
             "clockSynced": session.get("clockSynced"),
             "jitterMs": session.get("jitterMs"),
             "rttMs": session.get("rttMs"),
             "offsetMs": session.get("offsetMs"),
             "pendingMs": session.get("pendingMs"),
             "lateControlMaxMs": session.get("lateControlMaxMs"),
             "sessionNow": session.get("sessionNow")}
    last = None
    if evidence is not None:
        last = {"present": True, "path": evidence.get("path"),
                "bulk": evidence.get("bulk"), "links": evidence.get("links"),
                "directSetup": evidence.get("directSetup")}
    return {"report": "present", "route": route, "clock": clock,
            "decks": decks, "lastEvidence": last}


def build(reports, samples, expected_path, label, reason):
    clients = {}
    route_status = {}
    carrier_status = {}
    for name, report in reports.items():
        client = _snapshot(report)
        sample = samples.get(name) or unavailable("missing", "no sample attempted")
        client["carrier"] = sample
        clients[name] = client
        decks = client["decks"] or []
        route_status[name] = {
            "transportPath": (client["route"] or {}).get("transportPath"),
            "compatiblePeers": (client["route"] or {}).get("compatiblePeers"),
            "clockSettled": (client["clock"] or {}).get("clockSettled"),
            "decksReady": bool(decks) and all(deck["ready"] for deck in decks),
            "decksPlaying": bool(decks) and all(deck["nativePlaying"] for deck in decks)}
        carrier_status[name] = {"status": sample["status"], "path": sample["path"],
                                "bulk": sample["bulk"],
                                "otherCarrierBytes": sample["otherCarrierBytes"],
                                "fallback": sample["fallback"],
                                "detail": sample["detail"]}
    return {"label": label, "reason": reason, "expectedPath": expected_path,
            "clients": clients, "routeStatus": route_status,
            "carrierStatus": carrier_status}
