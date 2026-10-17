"""Offline target-only native tracerpt XML analysis; no device/network access."""
import argparse
from collections import Counter, defaultdict
from datetime import datetime
from hashlib import sha256
import json
from pathlib import Path
import re
from defusedxml.ElementTree import iterparse

NS = {"e": "http://schemas.microsoft.com/win/2004/08/events/event"}
XHCI, UCX = "Microsoft-Windows-USB-USBXHCI", "Microsoft-Windows-USB-UCX"


def number(text):
    text = text.strip()
    return int(text, 16 if text.lower().startswith("0x") else 10)


def timestamp(text):
    # Python 3.10 accepts microseconds, while native tracerpt writes 9 digits.
    normalized = re.sub(r"\.(\d+)", lambda m: "." + (m[1] + "000000")[:6], text)
    return datetime.fromisoformat(normalized.replace("Z", "+00:00"))


def field(event, name):
    node = event.find(".//e:Data[@Name='" + name + "']", NS)
    return node.text.strip() if node is not None and node.text is not None else None


def events(path):
    if not path.is_file() or not 0 < path.stat().st_size <= 128 * 1024 * 1024:
        raise ValueError("expected existing XML <=128 MiB")
    for _, event in iterparse(path, events=("end",)):
        if event.tag.rsplit("}", 1)[-1] != "Event":
            continue
        system = event.find("e:System", NS)
        if system is None:
            raise ValueError("missing System")
        provider = system.find("e:Provider", NS)
        time = system.find("e:TimeCreated", NS)
        if provider is None or time is None:
            raise ValueError("missing provider/time")
        yield event, provider.get("Name"), int(system.findtext("e:EventID", namespaces=NS)), time.get("SystemTime")
        event.clear()


def analyze(path, header, guest):
    targets, counts, first_stamp, descriptors = set(), Counter(), None, 0
    for event, provider, eid, stamp in events(path):
        counts[(provider or "EventTrace") + ":" + str(eid)] += 1
        first_stamp = first_stamp or stamp
        if provider == XHCI and eid == 4:
            vid, pid = field(event, "fid_idVendor"), field(event, "fid_idProduct")
            if vid is not None and pid is not None and number(vid) == 0x1D50 and number(pid) == 0x606F:
                targets.add(field(event, "fid_UsbDevice"))
                descriptors += 1
    if len(targets) != 1 or None in targets:
        raise ValueError("expected exactly one descriptor-identified USB-CAN")
    target, pipes = next(iter(targets)), defaultdict(set)
    for event, provider, eid, _ in events(path):
        if provider == UCX and eid == 6 and field(event, "fid_UsbDevice") == target:
            pipe, ep = field(event, "fid_PipeHandle"), field(event, "fid_bEndpointAddress")
            if pipe is None or ep is None:
                raise ValueError("missing target pipe/address")
            pipes[pipe].add(number(ep))
    if any(len(ep) != 1 for ep in pipes.values()):
        raise ValueError("ambiguous pipe/address")
    pipes = {pipe: next(iter(ep)) for pipe, ep in pipes.items()}
    if not {2, 129}.issubset(set(pipes.values())):
        raise ValueError("target bulk endpoints missing")
    # Native XML has +07:59 suffix inconsistent with this ETL's UTC Header.
    # Explicitly anchor its wall clock to the same ETL first Header record.
    first_wall = timestamp(first_stamp).replace(tzinfo=None)
    start = timestamp(header["log_start_utc"])
    query = timestamp(guest["query_before_utc"])
    transfers, identities, target_counts = [], [], Counter()
    for event, provider, eid, stamp in events(path):
        if field(event, "fid_UsbDevice") != target:
            continue
        target_counts[(provider or "EventTrace") + ":" + str(eid)] += 1
        if provider != UCX or eid not in (26, 27):
            continue
        pipe = field(event, "fid_PipeHandle")
        if pipe not in pipes:
            raise ValueError("unmapped target transfer pipe")
        endpoint = pipes[pipe]
        flags = number(field(event, "fid_URB_TransferFlags"))
        if bool(flags & 1) != bool(endpoint & 128):
            raise ValueError("direction/endpoint mismatch")
        utc = start + (timestamp(stamp).replace(tzinfo=None) - first_wall)
        transfers.append({"event": "submit" if eid == 26 else "complete", "endpoint": hex(endpoint),
            "length": number(field(event, "fid_URB_TransferBufferLength")),
            "urb_status": hex(number(field(event, "fid_URB_Hdr_Status"))), "nt_status": field(event, "fid_IRP_NtStatus"),
            "xml_system_time_as_exported": stamp, "utc_anchored_to_etl_header": utc.isoformat(),
            "relative_to_guest_query_s_not_latency": (utc - query).total_seconds()})
        identities.append((field(event, "fid_IRP_Ptr"), field(event, "fid_URB_Ptr"), pipe))
    if sum(counts.values()) != header["record_count"]:
        raise ValueError("XML/ETL record counts differ")
    return {"xml_bytes": path.stat().st_size, "xml_sha256": sha256(path.read_bytes()).hexdigest(),
        "records": sum(counts.values()), "provider_event_counts": dict(counts),
        "target_vid_pid": "1d50:606f", "target_device_count": len(targets), "target_descriptor_observations": descriptors,
        "mapped_endpoints": sorted(hex(ep) for ep in pipes.values()), "target_event_counts": dict(target_counts),
        "target_transfers": transfers, "same_request_identity_for_only_pair": len(identities) == 2 and None not in identities[0] and identities[0] == identities[1],
        "host_pair_duration_s": (datetime.fromisoformat(transfers[1]["utc_anchored_to_etl_header"]) - datetime.fromisoformat(transfers[0]["utc_anchored_to_etl_header"])).total_seconds() if len(transfers) == 2 else None,
        "target_bulk_counts": dict(Counter(t["endpoint"] + ":" + t["event"] for t in transfers)),
        "losses_reported_by_etl_header": {k: header[k] for k in ("EventsLost", "BufferLost")},
        "limitations": ["HeadersBusTrace has no CAN payload: correlate the sole 20-byte target OUT, not a host-decoded CAN ID.",
            "No IN events here cannot count requests submitted before capture.", "USB success is not physical CAN ACK/firmware response/continuous feedback.",
            "XML timezone suffix disagrees with ETL header; explicit same-file wall clock anchoring is used. Cross-machine differences are not latency."]}


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("xml", type=Path)
    p.add_argument("--header", type=Path, required=True)
    p.add_argument("--guest", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    args = p.parse_args()
    result = analyze(args.xml, json.loads(args.header.read_text()), json.loads(args.guest.read_text()))
    with args.output.open("x") as stream:
        stream.write(json.dumps(result, ensure_ascii=False, indent=2) + "\n")
    print(json.dumps(result, ensure_ascii=False))
