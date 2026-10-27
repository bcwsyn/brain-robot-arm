"""Explicit one-key receive-timing setup. No CAN transmission or ROS APIs.

Staged, not deployed. The native FIFO, original timestamp decoder and SDK
parser are unchanged from the two measured no-motion candidate sessions.
"""
import importlib.metadata
import math
import os
from pathlib import Path
import re
import subprocess

GROUP=re.compile(r'^/autogroup-(\d+) nice (-?\d+)$')


def kernel_receive_monotonic(stamp,now_monotonic,now_realtime):
    """Translate the original kernel receipt to a monotonic age, never re-date it.

    A future/invalid kernel stamp cannot establish fresh feedback. Returning
    None lets the original freshness gate remain closed until valid input.
    No threshold, timestamp, payload, clock setting or motion state is changed.
    """
    try:stamp=float(stamp)
    except (TypeError,ValueError,OverflowError):return None
    if (not all(math.isfinite(v) for v in (stamp,now_monotonic,now_realtime)) or
            stamp<=0 or stamp>now_realtime):return None
    return now_monotonic-(now_realtime-stamp)


def inspect_scope(pid, *, proc=Path('/proc'), cgroup_root=Path('/sys/fs/cgroup'),
                  getsid=os.getsid, getuid=os.getuid):
    """Refuse shell/shared sessions, foreign group members and CPU cgroup overrides."""
    target=proc/str(pid)
    uid=getuid()
    assert target.stat().st_uid==uid, 'Driver owner mismatch'
    assert (proc/'sys/kernel/sched_autogroup_enabled').read_text().strip()=='1'
    sid=getsid(pid)
    assert sid!=pid, 'Require the original ros2-run launcher session'
    group=(target/'autogroup').read_text().strip()
    assert GROUP.fullmatch(group), 'Unexpected autogroup format'
    members=[]
    for item in proc.iterdir():
        if not item.name.isdigit():continue
        try:
            if getsid(int(item.name))!=sid:continue
            assert item.stat().st_uid==uid, 'Foreign owner in driver session'
            argv=[v for v in (item/'cmdline').read_bytes().decode().split('\0') if v]
            assert any(Path(v).name=='piper_single_ctrl' for v in argv), 'Foreign process in driver session'
            assert (item/'autogroup').read_text().strip()==group
            members.append(int(item.name))
        except (FileNotFoundError,ProcessLookupError):continue
    assert set(members)=={sid,pid}, 'Require isolated original ros2-run and driver only'
    rows=(target/'cgroup').read_text().strip().splitlines()
    assert len(rows)==1 and rows[0].startswith('0::/'), 'Require known unified cgroup layout'
    relative=Path(rows[0][3:])
    assert '..' not in relative.parts
    effective=cgroup_root/str(relative).lstrip('/')
    while effective!=cgroup_root:
        assert not (effective/'cpu.weight').exists(), 'CPU cgroup controller overrides autogroup'
        effective=effective.parent
    return group, tuple(sorted(members))


def adjust_own_group(*, runner=subprocess.run, inspect=inspect_scope, proc=Path('/proc')):
    """Change only the calling driver's verified isolated ordinary CPU group."""
    pid=os.getpid()
    before,members=inspect(pid)
    match=GROUP.fullmatch(before)
    assert match and int(match[2])==0, 'Do not override an existing custom CPU weight'
    for task in (proc/str(pid)/'task').iterdir():
        try:
            assert os.sched_getscheduler(int(task.name))==os.SCHED_OTHER
            assert os.getpriority(os.PRIO_PROCESS,int(task.name))==0
        except ProcessLookupError:continue
    path=proc/str(pid)/'autogroup'
    def write(value):
        runner(['/usr/bin/sudo','-n','/usr/bin/tee',str(path)],input=f'{value}\n',
               text=True,stdout=subprocess.PIPE,stderr=subprocess.PIPE,check=True,timeout=2.)
    def rollback():
        current=path.read_text().strip()
        if current==f'/autogroup-{match[1]} nice -5':
            write(0)
            assert path.read_text().strip()==before, 'CPU group rollback failed'
    try:
        write(-5)
        after,members_after=inspect(pid)
        assert after==f'/autogroup-{match[1]} nice -5' and members_after==members
    except BaseException:
        rollback()
        raise
    return rollback,dict(before=before,after=after,session_members=members,
                         realtime_policy=False,global_settings_changed=False)


def configure(port, *, adjust=adjust_own_group):
    """Attach before ConnectPort; fail before enabling or sending motion commands."""
    assert os.environ.get('BRAIN_ROBOT_RECEIVE_TIMING')=='1', 'Explicit one-key activation required'
    assert importlib.metadata.version('python-can')=='4.6.1', 'Revalidate decoder version before use'
    assert port.channel_name=='can0' and port.recv_bus is not None
    assert port.send_bus is not port.recv_bus, 'Keep the original separate TX socket'
    assert not hasattr(port.recv_bus,'_piper_native_rx'), 'Duplicate receiver attachment'
    from .native_receiver import attach
    from .socket_observer import Observer
    rollback,priority=adjust()
    observer=Observer()
    try:
        assert observer.attach_port(port), 'Receive ancillary setup failed'
        worker=attach(port.recv_bus)
    except BaseException:
        # This failure occurs before ConnectPort and any motion/enable action.
        # Restore only our temporary group change; close only our own SDK port.
        try:rollback()
        finally:port.Close()
        raise
    return worker,observer,priority
