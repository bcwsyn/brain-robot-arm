"""One explicitly targeted USB-device reset; no CAN frame or arm command.

Leaves can0 DOWN for the caller to attach observation before activation.
No controller/host/arm reset and no firmware writes.
"""
from pathlib import Path
import fcntl,json,os,subprocess,time
root=Path(__file__).resolve().parent
sys=Path('/sys/bus/usb/devices/3-2')
assert (sys/'idVendor').read_text().strip()=='1d50'
assert (sys/'idProduct').read_text().strip()=='606f'
assert Path('/sys/class/net/can0/device').resolve()==sys.resolve()/'3-2:1.0'
bus=int((sys/'busnum').read_text());device=int((sys/'devnum').read_text())
assert bus==3
path=f'/dev/bus/usb/{bus:03d}/{device:03d}'
subprocess.run(['ip','link','set','can0','down'],check=True)
started=time.time();error=None;rc=None
fd=os.open(path,os.O_RDWR)
try:
    rc=fcntl.ioctl(fd,0x5514,0)  # Linux USBDEVFS_RESET = _IO('U',20).
except OSError as caught:error=repr(caught)
finally:os.close(fd)
r=dict(epoch=started,elapsed_s=time.time()-started,target=path,usb_device_path=str(sys),
       USBDEVFS_RESET_return=rc,error=error,no_CAN_frames_sent=True,can_left_down=True,
       full_controller_reset=False,arm_Reset_or_Disable=False)
(root/'usb_device_reset_result.json').write_text(json.dumps(r,indent=2)+'\n')
print(json.dumps(r))
if error:raise SystemExit(2)
