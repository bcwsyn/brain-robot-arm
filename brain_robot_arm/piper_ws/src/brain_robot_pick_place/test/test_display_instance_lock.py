"""Use disposable sleep processes to test actual launcher/lock helpers. No ROS/CAN."""
import os
from pathlib import Path
import signal
import re
import subprocess
import time

import pytest

SOURCE=Path(os.environ.get('BRAIN_ROBOT_TEST_STARTUP_SCRIPT',
    str(Path.home()/'start_brain_robot_cube_real.sh')))


def function(name):
    source=SOURCE.read_text()
    begin=source.index(name+'() {')
    return source[begin:source.index('\n}\n',begin)+3]


@pytest.mark.parametrize('tag,released_after_parent',[
    ('debug_image_view',True),('piper_driver',False),('visual_stack',False),
    ('gripper_can',False),('cube_detector',False)])
def test_display_cannot_strand_lock_but_control_children_keep_it(tmp_path,tag,released_after_parent):
    logs=tmp_path/'logs with spaces'
    logs.mkdir()
    environment={**os.environ,'XDG_RUNTIME_DIR':str(tmp_path),'LOG_DIR':str(logs),'TEST_TAG':tag,
                 'BRAIN_ROBOT_INSTANCE_WAIT':'0'}  # Exercise nonblocking exclusion explicitly.
    helpers='fail() { echo "$*" >&2; exit 1; }\n'+function('acquire_instance_lock')+'\n'+function('start_group')
    code='set -Eeuo pipefail\n'+helpers+'''
PIDS=()
acquire_instance_lock
start_group "$TEST_TAG" /bin/sleep 20
printf 'READY %s\\n' "${PIDS[0]}"
read -r finished
'''
    parent=subprocess.Popen(['bash','-c',code],env=environment,stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
    child=None
    def acquire():
        return subprocess.run(['bash','-c',helpers+'\nacquire_instance_lock'],
            env=environment,capture_output=True,text=True,timeout=2)
    try:
        assert parent.stdout.readline().startswith('[后台]')
        ready=parent.stdout.readline().strip()
        assert ready.startswith('READY '),ready
        child=int(ready.split()[1])
        deadline=time.monotonic()+2
        while os.getpgid(child)!=child:
            assert time.monotonic()<deadline
            time.sleep(.01)
        # Viewer descriptor closure must not release the live owner's lock.
        assert acquire().returncode==1
        inode=(tmp_path/'brain_robot/cube_real.lock').stat().st_ino
        parent.kill()  # Abrupt supervisor loss; no trap gets a chance to clean up.
        parent.communicate(timeout=2)
        assert os.kill(child,0) is None  # Child is actually still alive, not assumed dead.
        result=acquire()
        assert (result.returncode==0)==released_after_parent,result.stderr
        assert (tmp_path/'brain_robot/cube_real.lock').stat().st_ino==inode
    finally:
        if parent.poll() is None:
            parent.kill()
            parent.communicate(timeout=2)
        if child is not None:
            try: os.killpg(child,signal.SIGTERM)
            except ProcessLookupError: pass
    deadline=time.monotonic()+2
    while acquire().returncode!=0:
        assert time.monotonic()<deadline
        time.sleep(.02)


def test_only_display_child_closes_descriptor_without_unlock_or_inode_replacement():
    body=function('start_group')
    assert 'if [[ "$tag" == debug_image_view ]]; then' in body
    assert 'exec {INSTANCE_LOCK_FD}>&-' in body
    assert 'flock -u' not in body
    assert not re.search(r'(^|[;\n])\s*(?:rm|unlink)\s',body)
    assert body.index('exec {INSTANCE_LOCK_FD}>&-') < body.index('exec setsid "$@"')
    assert 'else\n    setsid "$@" >>"$logfile" 2>&1 &' in body
    assert 'PIDS+=("$!")' in body


def test_script_syntax():
    subprocess.run(['bash','-n',str(SOURCE)],check=True,timeout=3)


def lock_process(tmp_path, marker, waiting=True):
    """A fake task marks startup only after obtaining the real production lock."""
    environment={**os.environ,'XDG_RUNTIME_DIR':str(tmp_path),'MARKER':str(marker)}
    if waiting:
        environment.pop('BRAIN_ROBOT_INSTANCE_WAIT',None)  # Test actual production default.
    else:
        environment['BRAIN_ROBOT_INSTANCE_WAIT']='0'
    code='set -Eeuo pipefail\nfail() { echo "$*" >&2; exit 1; }\n'+function('acquire_instance_lock')+'''
acquire_instance_lock
printf started > "$MARKER"
read -r finished
'''
    return subprocess.Popen(['bash','-c',code],env=environment,start_new_session=True,
        stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)


def until(predicate, seconds=3):
    deadline=time.monotonic()+seconds
    while not predicate():
        assert time.monotonic()<deadline
        time.sleep(.02)


def finish(process):
    if process.poll() is None:
        process.communicate('done\n',timeout=3)


def abort_waiter(process):
    if process.poll() is None:
        os.killpg(process.pid,signal.SIGINT)
        process.communicate(timeout=3)


def test_default_repeated_command_waits_then_starts_after_old_cleanup(tmp_path):
    old_marker,new_marker=tmp_path/'old',tmp_path/'new'
    old=lock_process(tmp_path,old_marker)
    new=None
    try:
        until(old_marker.exists)
        inode=(tmp_path/'brain_robot/cube_real.lock').stat().st_ino
        new=lock_process(tmp_path,new_marker)
        assert '[等待]' in new.stdout.readline()
        assert new.poll() is None and not new_marker.exists()
        finish(old)
        until(new_marker.exists)
        assert old.returncode==0 and new.poll() is None
        assert (tmp_path/'brain_robot/cube_real.lock').stat().st_ino==inode
        finish(new)
        assert new.returncode==0
    finally:
        if new is not None: abort_waiter(new)
        finish(old)


def test_cancel_wait_never_starts_after_owner_later_exits(tmp_path):
    old_marker,new_marker=tmp_path/'old',tmp_path/'new'
    old=lock_process(tmp_path,old_marker)
    new=None
    try:
        until(old_marker.exists)
        new=lock_process(tmp_path,new_marker)
        assert '[等待]' in new.stdout.readline()
        abort_waiter(new)
        assert new.returncode!=0 and not new_marker.exists()
        finish(old)
        assert not new_marker.exists()
        probe=lock_process(tmp_path,tmp_path/'probe',waiting=False)
        until((tmp_path/'probe').exists)
        finish(probe)
        assert probe.returncode==0
    finally:
        if new is not None: abort_waiter(new)
        finish(old)


def test_multiple_invocations_queue_without_parallel_task_start(tmp_path):
    old=lock_process(tmp_path,tmp_path/'old')
    waiting=[]
    try:
        until((tmp_path/'old').exists)
        for i in range(2):
            child=lock_process(tmp_path,tmp_path/f'queued{i}')
            waiting.append(child)
            assert '[等待]' in child.stdout.readline()
        finish(old)
        until(lambda:any((tmp_path/f'queued{i}').exists() for i in range(2)))
        first=next(i for i in range(2) if (tmp_path/f'queued{i}').exists())
        second=1-first
        assert not (tmp_path/f'queued{second}').exists()
        assert waiting[second].poll() is None
        finish(waiting[first])
        until((tmp_path/f'queued{second}').exists)
        finish(waiting[second])
        assert all(p.returncode==0 for p in waiting)
    finally:
        for child in waiting: abort_waiter(child)
        finish(old)


@pytest.mark.parametrize('code,expected_text',[
    ('BRAIN_ROBOT_INSTANCE_WAIT=bad', '启动等待标志'),
    ('flock() { return 2; }', '启动锁检查失败')])
def test_bad_configuration_or_lock_IO_error_does_not_wait_forever(tmp_path,code,expected_text):
    program='fail() { echo "$*" >&2; exit 1; }\n'+function('acquire_instance_lock')+'\n'+code+'\nacquire_instance_lock'
    result=subprocess.run(['bash','-c',program],capture_output=True,text=True,timeout=2,
        env={**os.environ,'XDG_RUNTIME_DIR':str(tmp_path)})
    assert result.returncode==1 and expected_text in result.stderr
