import copy
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from xml.sax.saxutils import escape

from analyze_host_xml import analyze, number, timestamp, UCX, XHCI


def event(provider, eid, fields, fraction="000000000"):
    data = "".join('<Data Name="' + name + '">' + escape(value) + '</Data>' for name, value in fields.items())
    return '<Event><System><Provider Name="' + provider + '"/><EventID>' + str(eid) + '</EventID><TimeCreated SystemTime="2026-10-17T17:44:27.' + fraction + '+07:59"/></System><EventData>' + data + '</EventData></Event>'


class TestHostXml(unittest.TestCase):
    def fixture(self, change=None):
        rows = [event(XHCI, 4, {"fid_idVendor": "0x1d50", "fid_idProduct": "0x606f", "fid_UsbDevice": "target"})]
        for pipe, ep in (("out", "0x2"), ("in", "0x81")):
            rows.append(event(UCX, 6, {"fid_UsbDevice": "target", "fid_PipeHandle": pipe, "fid_bEndpointAddress": ep}))
        transfer = {"fid_UsbDevice": "target", "fid_PipeHandle": "out", "fid_URB_TransferFlags": "0x2", "fid_URB_TransferBufferLength": "0x14", "fid_URB_Hdr_Status": "0x40000000", "fid_IRP_Ptr": "request", "fid_URB_Ptr": "urb"}
        if change:
            transfer.update(change)
        rows.append(event(UCX, 26, transfer, "100000100"))
        done = copy.copy(transfer)
        done.update(fid_URB_Hdr_Status="0x0", fid_IRP_NtStatus="0x0")
        rows.append(event(UCX, 27, done, "100200000"))
        header = {"log_start_utc": "2026-10-17T09:44:27+00:00", "record_count": len(rows), "EventsLost": 0, "BufferLost": 0}
        guest = {"query_before_utc": "2026-10-17T09:44:27.2+00:00"}
        return '<Events xmlns="http://schemas.microsoft.com/win/2004/08/events/event">' + "".join(rows) + '</Events>', header, guest

    def run_fixture(self, change=None, count_delta=0):
        content, header, guest = self.fixture(change)
        header["record_count"] += count_delta
        with TemporaryDirectory(prefix="piper-host-xml-test-") as directory:
            path = Path(directory) / "test.xml"
            path.write_text(content)
            return analyze(path, header, guest)

    def test_native_hex_and_nine_fractional_digits(self):
        self.assertEqual(number(" 0x14 "), 20)
        self.assertEqual(timestamp("2026-10-17T17:44:27.123456789+07:59").microsecond, 123456)
        self.assertEqual(timestamp("2026-10-17T09:44:27.2Z").microsecond, 200000)

    def test_same_request_and_explicit_clock_anchor(self):
        result = self.run_fixture()
        self.assertTrue(result["same_request_identity_for_only_pair"])
        self.assertEqual(result["target_bulk_counts"], {"0x2:submit": 1, "0x2:complete": 1})
        self.assertEqual(result["host_pair_duration_s"], .0002)
        self.assertEqual(result["target_transfers"][0]["utc_anchored_to_etl_header"], "2026-10-17T09:44:27.100000+00:00")

    def test_direction_disagreement_rejected(self):
        with self.assertRaisesRegex(ValueError, "direction/endpoint"):
            self.run_fixture({"fid_URB_TransferFlags": "0x1"})

    def test_missing_pipe_rejected(self):
        with self.assertRaisesRegex(ValueError, "unmapped"):
            self.run_fixture({"fid_PipeHandle": "unknown"})

    def test_record_count_mismatch_rejected(self):
        with self.assertRaisesRegex(ValueError, "record counts"):
            self.run_fixture(count_delta=1)


if __name__ == "__main__":
    unittest.main()
