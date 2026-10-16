"""One fixed-interface endpoint experiment, not a generic recovery daemon.
No CAN send, Piper SDK, robot services, USB device reset or module reload.
Always attempt to rebind gs_usb in finally. Every command has a deadline.
"""
import hashlib
import json
import os
import subprocess
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
REPO = Path('/mnt/hgfs/ub')
DEVICE = Path('/sys/bus/usb/devices/3-2')
IFACE = Path('/sys/bus/usb/devices/3-2:1.0')
DRIVER = Path('/sys/bus/usb/drivers/gs_usb')
report = {'start_epoch': time.time(), 'scope': 'single verified gs_usb interface only',
          'no_CAN_frames_or_motion': True, 'no_USB_device_reset_or_module_reload': True,
          'commands': []}


def save():
    (ROOT/'endpoint_recovery.json').write_text(json.dumps(report, indent=2)+'\n')


def run(argv, timeout=5):
    start = time.monotonic()
    row = {'argv': argv}
    report['commands'].append(row)
    save()
    try:
        r = subprocess.run(argv, text=True, stdout=subprocess.PIPE,
                           stderr=subprocess.PIPE, timeout=timeout)
        row.update(rc=r.returncode, stdout=r.stdout, stderr=r.stderr,
                   elapsed_s=time.monotonic()-start)
    except subprocess.TimeoutExpired as e:
        row.update(rc=None, timed_out=True, elapsed_s=time.monotonic()-start)
        save()
        raise
    save()
    return r


def identity():
    return {key: (DEVICE/key).read_text().strip()
            for key in ('idVendor', 'idProduct', 'busnum', 'devnum')}


def verify():
    assert identity() == report['USB_identity'], 'USB device identity changed'


try:
    assert os.geteuid() == 0
    report['USB_identity'] = identity()
    assert report['USB_identity']['idVendor'] == '1d50'
    assert report['USB_identity']['idProduct'] == '606f'
    assert (IFACE/'driver').resolve() == DRIVER
    report['can_before'] = json.loads(run(['ip', '-j', '-s', '-d', 'link', 'show', 'can0']).stdout)[0]
    config = report['can_before']['linkinfo']['info_data']
    assert config['bittiming']['bitrate'] == 1000000
    assert abs(config['bittiming']['sample_point']-.75) < 1e-6
    assert report['can_before']['txqlen'] == 1000
    # Abort instead of interfering with any physical control owner.
    ps = subprocess.check_output(['ps', '-eo', 'pid=,comm=,args='], text=True)
    owner_tokens = ['/grasp_lift_executor ', '/piper_jog_adapter ',
                    '/piper_ctrl_single_node ', '/move_group ', '/servo_node_main ']
    owners = [line.split(None, 2)[:2] for line in ps.splitlines()
              if any(token in line for token in owner_tokens)]
    report['active_control_owners'] = owners
    assert not owners, 'Physical control owner is still running'
    save()
    # This is interface release solely to read kernel-owned endpoint status.
    # It is not USBDEVFS_RESET, unbinding xHCI, or restarting all gs_usb devices.
    verify()
    try:
        r = run(['sh', '-c', "printf '%s' '3-2:1.0' > /sys/bus/usb/drivers/gs_usb/unbind"])
        assert r.returncode == 0
        assert not (IFACE/'driver').exists()
        verify()
        r = run([str(ROOT/'probe_usb_endpoints'), '--clear-confirmed-halt'], timeout=6)
        report['endpoint_probe_rc'] = r.returncode
        if r.returncode == 0:
            report['endpoint_probe'] = json.loads(r.stdout)
    finally:
        verify()
        if not (IFACE/'driver').exists():
            r = run(['sh', '-c', "printf '%s' '3-2:1.0' > /sys/bus/usb/drivers/gs_usb/bind"])
            report['rebind_rc'] = r.returncode
        report['driver_rebound'] = (IFACE/'driver').resolve() == DRIVER
        save()
    assert report['driver_rebound']
    names = [p.name for p in (IFACE/'net').iterdir()]
    report['new_netdev_names'] = names
    assert names == ['can0'], 'Unexpected netdev identity, no guessed interface configuration'
    for argv in [
        ['ip', 'link', 'set', 'can0', 'type', 'can', 'bitrate', '1000000', 'sample-point', '0.75'],
        ['ip', 'link', 'set', 'can0', 'txqueuelen', '1000'],
        ['ip', 'link', 'set', 'can0', 'up']]:
        r = run(argv)
        if r.returncode:
            report['activation_failed'] = True
            break
    r = run(['/usr/bin/python3', str(REPO/'.agents/skills/summary-first-diagnostics/scripts/counter_probe.py'),
             '--netdev', 'can0', '--duration', '4'], timeout=7)
    report['counter_probe'] = json.loads(r.stdout) if r.returncode == 0 else {'unknown': True, 'rc': r.returncode}
    report['can_after'] = json.loads(run(['ip', '-j', '-s', '-d', 'link', 'show', 'can0']).stdout)[0]
except BaseException as exc:
    report['exception'] = repr(exc)
finally:
    report['end_epoch'] = time.time()
    save()
print(json.dumps({k: report.get(k) for k in ('USB_identity', 'active_control_owners',
    'endpoint_probe', 'rebind_rc', 'driver_rebound', 'new_netdev_names',
    'activation_failed', 'counter_probe', 'exception')}, indent=2))
raise SystemExit(0 if report.get('counter_probe', {}).get('receiving') is True else 2)
