"""Failure-report helpers for the four-DJ acceptance timeout path.

Pure builders only: the acceptance harness supplies saved or freshly sampled
reports, and this module keeps route status separate from bulk counters.
"""


def unavailable(status, detail=""):
    return {"status": status, "bulk": None, "path": None, "links": None,
            "otherCarrierBytes": None, "fallback": None, "detail": detail}


def fresh_sample(evidence, expected_path):
    if not isinstance(evidence, dict):
        return unavailable("missing", "no transport evidence")
    bulk = evidence.get("bulk")
    if (not isinstance(bulk, dict) or "directBytes" not in bulk or
            "relayBytes" not in bulk):
        return unavailable("missing", "transport evidence has no bulk counters")
    other = bulk["relayBytes"] if expected_path == "direct" else bulk["directBytes"]
    return {"status": "fresh", "bulk": {"directBytes": bulk["directBytes"],
                                       "relayBytes": bulk["relayBytes"]},
            "path": evidence.get("path"), "links": evidence.get("links"),
            "otherCarrierBytes": other,
            "fallback": other > 0 if expected_path == "direct" else None,
            "detail": ""}


def classify_sample(before_present, processed, evidence, expected_path):
    if not processed:
        return unavailable("stale" if before_present else "missing",
                           "transport-evidence request was not acknowledged")
    if not evidence:
        return unavailable("reset", "request acknowledged; transportEvidence is empty")
    return fresh_sample(evidence, expected_path)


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
                "bulk": evidence.get("bulk"), "links": evidence.get("links")}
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
