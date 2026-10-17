"""Inspect a local ETL container without claiming to decode USB payloads.

Run with the isolated dissect.etl environment. Does not access any device,
network, event payload decoder, or robot runtime. Raw host ETL stays private.
"""
import argparse
from collections import Counter
from datetime import datetime
from hashlib import sha256
from importlib.metadata import version
import json
from pathlib import Path
from uuid import UUID

from dissect.etl import ETL


def inspect(path, query):
    if not path.is_file() or not 0 < path.stat().st_size <= 128 * 1024 * 1024:
        raise ValueError("expected an existing ETL <= 128 MiB")
    if query.tzinfo is None:
        raise ValueError("query timestamp must include a timezone")
    providers = Counter()
    count = 0
    earliest = latest = None
    with path.open("rb") as stream:
        etl = ETL(stream)
        for record in etl:
            count += 1
            if count > 2_000_000:
                raise ValueError("event budget exceeded; no complete summary")
            header = record.header
            stamp = header.timestamp
            earliest = stamp if earliest is None else min(earliest, stamp)
            latest = stamp if latest is None else max(latest, stamp)
            # EventHeader's ProviderId is a Windows GUID in little-endian form.
            # Do not use the package's differing EventHeader provider_id helper.
            if type(header).__name__ == "EventHeader":
                providers[str(UUID(bytes_le=bytes(header.header.ProviderId)))] += 1
        result = {
            "etl_bytes": path.stat().st_size,
            "sha256": sha256(path.read_bytes()).hexdigest(),
            "log_start_utc": etl.start.isoformat(),
            "log_end_utc": etl.end.isoformat(),
            "log_duration_s": (etl.end - etl.start).total_seconds(),
            "query_utc": query.isoformat(),
            "query_within_log_interval": etl.start <= query <= etl.end,
            "record_count": count,
            "event_range_utc": [x.isoformat() if x else None for x in (earliest, latest)],
            "provider_event_counts": dict(providers),
            "EventsLost": int(etl.logfile_header.header.EventsLost),
            "BufferLost": int(etl.logfile_header.header.BufferLost),
            "dissect_etl_version": version("dissect.etl"),
            "payload_decoding_validated": False,
            "limitation": "Header-only inspection. USB payload status and target mapping remain unverified; use native Windows decoded XML/schema.",
        }
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("etl", type=Path)
    parser.add_argument("--query-utc", required=True)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    result = inspect(args.etl, datetime.fromisoformat(args.query_utc))
    content = json.dumps(result, ensure_ascii=False, indent=2) + "\n"
    if args.output:
        with args.output.open("x") as stream:
            stream.write(content)
    print(content, end="")
