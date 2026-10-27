"""Empty-return recovery only; no ROS, devices or robot command transport."""
import importlib
import os
from pathlib import Path
from types import SimpleNamespace as S
import pytest

candidate = os.environ.get('BRAIN_ROBOT_RETURN_TEST_ROOT', str(Path.home()))
import sys
sys.path.insert(0, candidate)
returning = importlib.import_module('piper_return_zero_resume')
policy = importlib.import_module('piper_runtime_can_resume')


@pytest.fixture
def trial(tmp_path):
    supervisor = tmp_path/'session_123'; supervisor.mkdir(mode=0o700)
    original = tmp_path/'original'; original.mkdir()
    rows = ['STATE\tWAITING_FOR_LEVEL_ALIGN']+['STATE\t'+s for s in returning.RELEASE_SEQUENCE]
    raw = ('\n'.join(rows)+'\n').encode()
    (original/'runtime_recovery.journal').write_bytes(raw)
    config = tmp_path/'config'; config.write_text('original geometry')
    intent = supervisor/'return_zero.intent'
    value = {'schema': 'PIPER_RETURN_ZERO_V1', 'session': supervisor.name,
        'scene_sha256': 'scene123', 'target_rad': [0.]*6, 'release_log': str(original),
        'release_prefix_bytes': len(raw), 'release_prefix_sha256': returning.digest(raw),
        'files': {str(config): returning.digest(config.read_bytes())}}
    returning.publish_private(intent, value)
    def interrupt(root, resumed=False, reason='CAN_RX_STALLED_3S'):
        if resumed:
            root.mkdir()
            (root/'runtime_recovery.journal').write_text('')
        returning.append_record(root, 'RETURN\tRESUMING_ZERO_ONLY' if resumed else 'RETURN\tRELEASE_RETREAT_CONFIRMED')
        returning.append_record(root, 'RETURN\tZERO_RETURN_ACTIVE')
        with (root/'runtime_recovery.journal').open('a') as out:
            out.write('STATE\tWAITING_FOR_LEVEL_ALIGN\n' if resumed else '')
            out.write('CAN_FAULT_STOP\nSTATE\tFAULT_ESTOP\n')
        (root/'can_health.log').write_text(reason+': stop\nCAN_STOP_ACKNOWLEDGED: receipt\n')
    interrupt(original)
    def classify(root=original):
        return policy.classify(root, return_intent=str(intent), session=supervisor.name, scene_sha='scene123')
    return S(root=original, supervisor=supervisor, intent=intent, value=value,
             config=config, classify=classify, interrupt=interrupt)


@pytest.mark.parametrize('fault', ['CAN_RX_STALLED_3S', 'GS_USB_ECHO_ID_ERROR', 'CAN_INTERFACE_LOST'])
def test_original_release_and_return_only_recover(trial, fault):
    (trial.root/'can_health.log').write_text(fault+': stop\nCAN_STOP_ACKNOWLEDGED: receipt\n')
    result = trial.classify()
    assert result['eligible'] and result['resume_kind'] == 'return_zero_only'
    assert not result['checkpoint'] and not result['old_trajectory_replay']
    assert not result['frozen_target_restored']


def test_repeated_return_fault_never_returns_to_grasp_or_frozen_depth(trial):
    for i in range(4):
        root = trial.root.parent/('resume_'+str(i))
        trial.interrupt(root, resumed=True)
        assert trial.classify(root)['resume_kind'] == 'return_zero_only'
        assert not (root/'frozen_model.checkpoint').exists()


@pytest.mark.parametrize('record', ['USER_SIGNAL', 'EXTERNAL_STOP', 'UNKNOWN',
    'RETURN\tDISABLE_STARTED', 'RETURN\tZERO_REACHED', 'STATE\tRELEASING',
    'STATE\tNEW_UNKNOWN_STATE', 'STATE\tCLOSING_GRIPPER'])
def test_operator_disable_and_post_release_unknown_states_veto(trial, record):
    with (trial.root/'runtime_recovery.journal').open('a') as out: out.write(record+'\n')
    assert not trial.classify()['eligible']


@pytest.mark.parametrize('reason', ['CAN_STOP_NOT_ACKNOWLEDGED: failed',
    'REQUIRED_CONTROL_PROCESS_EXITED: crash', '', 'no known fault'])
def test_missing_stop_or_unproven_can_never_resume(trial, reason):
    (trial.root/'can_health.log').write_text(reason+'\n')
    assert not trial.classify()['eligible']


@pytest.mark.parametrize('change', ['scene', 'session', 'config', 'prefix', 'mode', 'missing', 'active'])
def test_return_intent_and_scene_binding_cannot_be_renewed(trial, change):
    if change == 'scene':
        assert not policy.classify(trial.root, return_intent=trial.intent,
            session=trial.supervisor.name, scene_sha='different')['eligible']; return
    if change == 'session':
        assert not policy.classify(trial.root, return_intent=trial.intent,
            session='another_session', scene_sha='scene123')['eligible']; return
    if change == 'config': trial.config.write_text('changed geometry')
    if change == 'prefix':
        p = trial.root/'runtime_recovery.journal'; p.write_text(p.read_text().replace('RELEASED', 'RELEASING'))
    if change == 'mode': trial.intent.chmod(0o644)
    if change == 'missing': trial.intent.unlink()
    if change == 'active':
        p = trial.root/'runtime_recovery.journal'; p.write_text(p.read_text().replace('RETURN\tZERO_RETURN_ACTIVE\n', ''))
    assert not trial.classify()['eligible']


def test_intent_is_no_clobber_and_original_release_is_required(trial):
    with pytest.raises(FileExistsError): returning.publish_private(trial.intent, trial.value)
    assert returning.released(list(returning.RELEASE_SEQUENCE))
    for i in range(len(returning.RELEASE_SEQUENCE)):
        assert not returning.released(list(returning.RELEASE_SEQUENCE)[:i])
    assert not returning.released(list(returning.RELEASE_SEQUENCE)+['RELEASING'])


@pytest.mark.parametrize('q', [[0.]*6, [.0, 2.27, -1.8, .03, 1., -.4], [.1, .256, -.208, .01, .12, -.03]])
def test_original_straight_joint_return_shape_and_spacing(q):
    path = returning.joint_path(q)
    assert path[0] == q and path[-1] == [0.]*6
    assert all(max(abs(a-b) for a,b in zip(x,y)) <= .002+1e-12 for x,y in zip(path,path[1:]))
    assert all(min(a,0)-1e-12 <= v <= max(a,0)+1e-12 for p in path for a,v in zip(q,p))


@pytest.mark.parametrize('goal', [[1.]*6, [float('nan')]*6, [0.]*5])
def test_no_changed_or_nonfinite_zero_goal(goal):
    with pytest.raises(ValueError): returning.joint_path([0.]*6, goal)


def can_fixture():
    raw = object.__new__(returning.PassiveCan)
    raw.status = {}; raw.gripper = None; raw.fault = None
    for i in range(0x261,0x267): raw.accept(i, bytes([0,0,0,0,0,0x40,0,0]), 100., 100.)
    data = (98500).to_bytes(4, 'big')+b'\x00\x00\x40\x00'
    raw.accept(0x2A8, data, 100., 100.)
    return raw


def test_passive_fresh_enable_and_original_opening():
    assert can_fixture().ready(100.1, .099)
    assert not can_fixture().ready(100.3, .099)
    assert not can_fixture().ready(99.9, .099)


@pytest.mark.parametrize('code', [0, 0x41, 0x42, 0x44, 0x50, 0x60, 0xC0])
def test_disabled_axis_or_fault_is_permanent_veto(code):
    raw = can_fixture()
    raw.accept(0x263, bytes([0,0,0,0,0,code,0,0]), 100.1, 100.1)
    assert raw.fault and not raw.ready(100.1, .099)


@pytest.mark.parametrize('opening,status', [(25000,0x40),(101500,0x40),(98500,0),(98500,0x60)])
def test_closed_out_of_original_range_or_faulted_gripper_rejected(opening,status):
    raw = can_fixture()
    raw.accept(0x2A8, opening.to_bytes(4,'big')+bytes([0,0,status,0]), 100.1, 100.1)
    assert not raw.ready(100.1,.099)


def test_old_queued_and_future_kernel_frames_do_not_refresh_state():
    raw = can_fixture()
    data = bytes([0,0,0,0,0,0x40,0,0])
    raw.accept(0x261,data,99.,101.)
    raw.accept(0x261,data,102.,101.)
    assert raw.status[0x261][0] == 100.
    assert not raw.ready(101., .099)


def test_start_change_or_stale_feedback_cannot_reach_reset_request():
    review = object.__new__(returning.ReturnReview)
    review.feedback = S(positions=[0.]*6)
    review.ready = lambda opening: True
    review.confirm_start([0.]*6)
    with pytest.raises(ValueError): review.confirm_start([.002]*6)
    review.ready = lambda opening: False
    with pytest.raises(ValueError): review.confirm_start([0.]*6)


def test_actual_shell_return_branch_does_not_start_search_or_regrasp():
    source = (Path(candidate)/'start_brain_robot_cube_real.sh').read_text()
    begin = source.index('run_return_zero_only() {')
    body = source[begin:source.index('\n}\n',begin)]
    for forbidden in ('run_automatic_sequence','restart_visual_sequence',
                      'execute_grasp_sequence','start_rgb_camera','start_astra_camera','resume_frozen_sequence'):
        assert forbidden not in body
    assert body.index('return_helper verify') < body.index('enable_physical_motion')
    assert body.index('return_helper reset') < body.index('wait_for_zero_reset || return 1') < body.index('disable_after_confirmed_reset || return 1')
    disable = source[source.index('disable_after_confirmed_reset() {'):source.index('wait_for_grasp_release_and_finalize() {')]
    assert disable.index('DISABLE_STARTED') < disable.index('/enable_srv')


@pytest.mark.parametrize('fail_stage', ['', 'verify', 'enable', 'reset', 'arrival', 'disable'])
def test_actual_shell_return_flow_never_skips_failed_gate(tmp_path, fail_stage):
    import subprocess
    source = (Path(candidate)/'start_brain_robot_cube_real.sh').read_text()
    begin = source.index('run_return_zero_only() {')
    function = source[begin:source.index('\n}\n',begin)+3]
    setup = '''
RUNTIME_ATTEMPT=1
RUNTIME_PRIOR_LOG_DIR=previous
wait_for_startup_graph() { :; }
wait_for_joint_feedback() { :; }
apply_support_scene() { :; }
stop_startup_session() { :; }
return_helper() { echo "$1" >> "$EVENTS"; [[ "$FAIL_STAGE" != "$1" ]]; }
enable_physical_motion() { echo enable >> "$EVENTS"; [[ "$FAIL_STAGE" != enable ]]; }
wait_for_zero_reset() { echo arrival >> "$EVENTS"; [[ "$FAIL_STAGE" != arrival ]]; }
disable_after_confirmed_reset() { echo disable >> "$EVENTS"; [[ "$FAIL_STAGE" != disable ]]; }
'''
    result = subprocess.run(['bash','-c','set -Eeuo pipefail\n'+setup+function+'\nrun_return_zero_only'],
        env={**os.environ, 'EVENTS':str(tmp_path/'events'), 'FAIL_STAGE':fail_stage},
        capture_output=True, text=True, timeout=3.)
    stages = ['verify','enable','reset','arrival','disable']
    expected = stages if not fail_stage else stages[:stages.index(fail_stage)+1]
    assert (tmp_path/'events').read_text().splitlines() == expected
    assert (result.returncode == 0) == (not fail_stage)


def test_actual_supervisor_repeated_return_faults_never_regrasp(tmp_path):
    import subprocess
    source = (Path(candidate)/'start_brain_robot_cube_real.sh').read_text()
    watcher = tmp_path/'watcher'
    watcher.write_text('#!/bin/bash\ntouch "$1"\nsleep 30\n'); watcher.chmod(0o700)
    setup = r'''
fail() { exit 71; }
cleanup() { :; }
run_cube_attempt() {
  LOG_DIR="$LOG_ROOT/log_$RUNTIME_ATTEMPT"; mkdir -p "$LOG_DIR"
  printf '%s\n' "$LOG_DIR" > "$RUNTIME_SUPERVISOR_DIR/attempt_${RUNTIME_ATTEMPT}.logdir"
  printf 'scene123\n' > "$LOG_DIR/support_scene.sha256"
  echo "${recovery_kind:-initial}" >> "$LOG_ROOT/modes"
  /usr/bin/python3 - "$LOG_DIR" "$RETURN_RESUME_INTENT" "$RUNTIME_SUPERVISOR_DIR" "$RUNTIME_ATTEMPT" <<'PY'
import sys
from pathlib import Path
import piper_return_zero_resume as m
root, intent, supervisor = map(Path,sys.argv[1:4]); attempt=int(sys.argv[4])
if not attempt:
    raw=('\n'.join('STATE\t'+s for s in m.RELEASE_SEQUENCE)+'\n').encode()
    (root/'runtime_recovery.journal').write_bytes(raw)
    m.publish_private(intent,dict(schema='PIPER_RETURN_ZERO_V1',session=supervisor.name,
        scene_sha256='scene123',target_rad=[0.]*6,release_log=str(root),
        release_prefix_bytes=len(raw),release_prefix_sha256=m.digest(raw),files={}))
    m.append_record(root,'RETURN\tRELEASE_RETREAT_CONFIRMED')
else:
    (root/'runtime_recovery.journal').touch()
    m.append_record(root,'RETURN\tRESUMING_ZERO_ONLY')
m.append_record(root,'RETURN\tZERO_RETURN_ACTIVE')
with (root/'runtime_recovery.journal').open('a') as out:
    out.write('STATE\tWAITING_FOR_LEVEL_ALIGN\n' if attempt else '')
    out.write('CAN_FAULT_STOP\nSTATE\tFAULT_ESTOP\n')
(root/'can_health.log').write_text('GS_USB_ECHO_ID_ERROR: stop\nCAN_STOP_ACKNOWLEDGED: yes\n')
PY
  if (( RUNTIME_ATTEMPT < 2 )); then exit 75; fi
  exit 0
}
'''
    functions = ''
    for name in ('can_resume_enabled','can_resume_budget_available',
                 'runtime_operator_stop','runtime_supervisor_cleanup','run_runtime_supervisor'):
        begin = source.index(name+'() {')
        functions += '\n'+source[begin:source.index('\n}\n',begin)+3]
    result = subprocess.run(['bash','-c','set -Eeuo pipefail\n'+setup+functions+'\nrun_runtime_supervisor'],
        env={**os.environ,'PYTHONPATH':candidate,'LOG_ROOT':str(tmp_path),
            'RUNTIME_STOP_OBSERVER':str(watcher),'RUNTIME_RECOVERY_HELPER':candidate+'/piper_runtime_can_resume.py',
            'CAN_AUTO_RESUME':'1','CAN_RESUME_MAX':'unlimited','RESUME_CURRENT_POSE':'0',
            'P4_OPEN_LOOP':'0','DEPTH_ONLY_TARGET':'0','STOP_AFTER_TARGET_ACQUIRED':'0',
            'STARTUP_CHECK_ONLY':'0'},capture_output=True,text=True,timeout=10.)
    assert result.returncode == 0, result.stderr+result.stdout
    assert (tmp_path/'modes').read_text().splitlines() == ['initial','return_zero_only','return_zero_only']
