"""Offline geometry/CLI/startup contract; no ROS runtime or physical output."""
import ast
import copy
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

PICK = Path(__file__).parents[1]
SCRIPT = PICK / 'scripts/apply_support_scene.py'
ENTRY = Path(os.environ.get('BRAIN_ROBOT_TEST_STARTUP_SCRIPT',
                          str(PICK.parents[2] / 'scripts/start_brain_robot_cube_real.sh')))
if not ENTRY.exists():
    ENTRY = Path.home() / 'start_brain_robot_cube_real.sh'
spec = importlib.util.spec_from_file_location('support_scene_under_test', SCRIPT)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


def example():
    # Synthetic unit geometry only, not physical scene acceptance.
    return {'schema': 'piper_support_scene_v1', 'frame_id': 'base_link',
            'deployment_permitted': False, 'provenance': 'synthetic unit fixture',
            'objects': [{'id': 'piper_support_fixture', 'center_m': [.4, 0., -.05],
                         'dimensions_m': [.6, .5, .1], 'quaternion_xyzw': [0., 0., 0., 1.]}]}


@pytest.mark.parametrize('readonly,completes,expected_calls',[
    (True,[False,True],2),(True,[True],1),(False,[True],1),
    (True,[False,False],2),(False,[False],1)])
def test_scene_read_retry_keeps_total_deadline_and_never_repeats_apply(readonly,completes,expected_calls):
    elapsed=[0.];calls=[];removed=[];cancelled=[];budgets=[]
    result=SimpleNamespace(success=False)
    def call_async(request):
        index=len(calls);calls.append(request);done=[False]
        return SimpleNamespace(index=index,done=lambda:done[0],result=lambda:result if done[0] else None,
            mark=lambda:done.__setitem__(0,True),cancel=lambda:cancelled.append(index))
    client=SimpleNamespace(call_async=call_async,remove_pending_request=lambda f:removed.append(f.index))
    def wait(future,seconds):
        budgets.append(seconds)
        if completes[future.index]:elapsed[0]+=.001;future.mark()
        else:elapsed[0]+=seconds
    if any(completes):
        assert module.bounded_scene_call(client,'request',wait,lambda:8.-elapsed[0],readonly) is result
    else:
        with pytest.raises(TimeoutError):
            module.bounded_scene_call(client,'request',wait,lambda:8.-elapsed[0],readonly)
    assert len(calls)==expected_calls and elapsed[0]<=8.
    assert removed==cancelled
    assert budgets[0]==(4. if readonly else 8.)
    if not readonly:assert len(calls)==1


def test_scene_timeout_does_not_send_even_read_when_common_deadline_expired():
    client=SimpleNamespace(call_async=lambda _:pytest.fail('Deadline must be checked before sending'))
    with pytest.raises(TimeoutError):module.bounded_scene_call(client,None,lambda *_:None,lambda:0.,True)


def waiting_client():
    calls, removed, cancelled = [], [], []
    def send(request):
        done=[False]
        result=SimpleNamespace(success=True)
        future=SimpleNamespace(done=lambda:done[0],result=lambda:result,
            finish=lambda:done.__setitem__(0,True),cancel=lambda:cancelled.append(len(calls)),
            response=result)
        calls.append(future)
        return future
    client=SimpleNamespace(srv_name='/fixture_scene',call_async=send,
        wait_for_service=lambda **_:True,remove_pending_request=removed.append)
    return client,calls,removed,cancelled


def test_waiting_reads_recover_after_many_timeouts_without_transaction_deadline():
    client,calls,removed,cancelled=waiting_client();events=[];budgets=[]
    def wait(future,seconds):
        budgets.append(seconds)
        if len(calls)==20:future.finish()
    result=module.waiting_scene_call(client,None,wait,lambda:True,.01,'GET_BEFORE',
        readonly=True,emit=lambda **event:events.append(event),sleep=lambda _:None)
    assert result.success and len(calls)==20 and len(removed)==len(cancelled)==19
    assert budgets==[.01]*20 and events[-1]['status']=='RESPONSE'
    assert all(event['stage']=='GET_BEFORE' and event['service']=='/fixture_scene' for event in events)


def test_unknown_apply_is_sent_once_and_reconciled_by_readback_not_fake_ack():
    client,calls,removed,cancelled=waiting_client();reads=[]
    def reconcile():reads.append(True);return len(reads)==3
    result=module.waiting_scene_call(client,None,lambda *_:None,lambda:True,.01,'APPLY',
        reconcile=reconcile,sleep=lambda _:None)
    assert result is module.APPLY_CONFIRMED_BY_READBACK
    assert len(calls)==1 and len(reads)==3 and len(removed)==len(cancelled)==1


def test_explicit_apply_rejection_during_readback_still_wins():
    client,calls,_,_=waiting_client()
    def reconcile():
        calls[0].response.success=False;calls[0].finish();return True
    with pytest.raises(RuntimeError,match='MoveIt rejected'):
        module.waiting_scene_call(client,None,lambda *_:None,lambda:True,.01,'APPLY',
            reconcile=reconcile,sleep=lambda _:None)
    assert len(calls)==1


def test_unknown_apply_keeps_original_future_for_a_late_real_ack():
    client,calls,_,_=waiting_client();waits=[]
    def wait(future,_):
        waits.append(True)
        if len(waits)==3:future.finish()
    result=module.waiting_scene_call(client,None,wait,lambda:True,.01,'APPLY',
        reconcile=lambda:False,sleep=lambda _:None)
    assert result is calls[0].response and len(calls)==1


@pytest.mark.parametrize('readonly',[False,True])
def test_waiting_scene_cancel_never_accepts_a_late_response(readonly):
    client,calls,removed,cancelled=waiting_client();alive=[True]
    def wait(future,_):future.finish();alive[0]=False
    with pytest.raises(InterruptedError):
        module.waiting_scene_call(client,None,wait,lambda:alive[0],.01,'CANCEL',readonly=readonly)
    assert len(calls)==1


def test_waiting_scene_no_request_before_discovery_or_after_initial_cancel():
    client,calls,_,_=waiting_client();discoveries=[]
    def discover(**_):discoveries.append(True);return len(discoveries)==4
    client.wait_for_service=discover
    module.waiting_scene_call(client,None,lambda f,_:f.finish(),lambda:True,.01,'DISCOVER',
        readonly=True,sleep=lambda _:None)
    assert len(discoveries)==4 and len(calls)==1
    with pytest.raises(InterruptedError):
        module.waiting_scene_call(client,None,lambda *_:None,lambda:False,.01,'CANCEL')
    assert len(calls)==1


def snapshot_verifier(before,expected):
    tree=ast.parse(SCRIPT.read_text())
    method=next(n for n in ast.walk(tree) if isinstance(n,ast.FunctionDef) and n.name=='verify_snapshot')
    namespace=dict(before=before,old={x.id:x for x in before.world.collision_objects},expected=expected,
                   matches=lambda actual,wanted,state,cache,stage:module.same_box(actual,wanted))
    exec(compile(ast.Module(body=[method],type_ignores=[]),str(SCRIPT),'exec'),namespace)
    return namespace['verify_snapshot']


@pytest.mark.parametrize('change',['acm','unrelated_missing','unrelated_changed','wrong_support'])
def test_pending_apply_readback_cannot_weaken_original_scene_baseline(change):
    support=fake_object();unrelated=copy.deepcopy(support);unrelated.id='fixture_existing'
    before=SimpleNamespace(world=SimpleNamespace(collision_objects=[unrelated]),allowed_collision_matrix='original',robot_state=None)
    after=copy.deepcopy(before);after.world.collision_objects.append(copy.deepcopy(support))
    verify=snapshot_verifier(before,[support])
    if change=='acm':after.allowed_collision_matrix='modified'
    elif change=='unrelated_missing':after.world.collision_objects.pop(0)
    elif change=='unrelated_changed':after.world.collision_objects[0].primitive_poses[0].position.z+=.001
    else:after.world.collision_objects[1].primitive_poses[0].position.z+=.001
    with pytest.raises(RuntimeError):verify(after,allow_missing=True)


def test_pending_apply_missing_support_waits_but_final_verification_still_rejects():
    before=SimpleNamespace(world=SimpleNamespace(collision_objects=[]),allowed_collision_matrix='original',robot_state=None)
    verify=snapshot_verifier(before,[fake_object()])
    assert verify(copy.deepcopy(before),allow_missing=True)[0] is False
    with pytest.raises(RuntimeError,match='readback'):verify(copy.deepcopy(before))
    after=copy.deepcopy(before);after.world.collision_objects.append(fake_object())
    assert verify(after)[0] is True


def test_geometry_is_explicit_no_implicit_table_or_base_clearance_cutout():
    data = example()
    assert module.geometry(data) == data['objects']
    assert module.geometry(data)[0]['dimensions_m'] == [.6, .5, .1]


def fake_object():
    def pose():
        return SimpleNamespace(position=SimpleNamespace(x=0., y=0., z=0.),
                               orientation=SimpleNamespace(x=0., y=0., z=0., w=1.))
    primitive_pose = pose()
    primitive_pose.position.x, primitive_pose.position.z = .4, -.05
    return SimpleNamespace(id='piper_support_fixture', header=SimpleNamespace(frame_id='base_link'),
                           primitives=[SimpleNamespace(type=1, dimensions=[.6, .5, .1])],
                           primitive_poses=[primitive_pose], pose=pose(), meshes=[], planes=[],
                           mesh_poses=[], plane_poses=[], subframe_names=[], subframe_poses=[])


@pytest.mark.parametrize('change', ['dimension', 'translation', 'rotation', 'frame',
                                    'extra_mesh', 'missing_primitive', 'nan_object_origin',
                                    'nan_shape_origin', 'extra_subframe'])
def test_readback_checks_geometry_not_just_existing_id(change):
    expected, actual = fake_object(), fake_object()
    if change == 'dimension': actual.primitives[0].dimensions[0] += .001
    elif change == 'translation': actual.primitive_poses[0].position.z += .001
    elif change == 'rotation': actual.primitive_poses[0].orientation.x = .1
    elif change == 'frame': actual.header.frame_id = 'world'
    elif change == 'extra_mesh': actual.meshes = [object()]
    elif change == 'missing_primitive': actual.primitives = []
    elif change == 'nan_object_origin': actual.pose.position.x = float('nan')
    elif change == 'nan_shape_origin': actual.primitive_poses[0].position.x = float('nan')
    elif change == 'extra_subframe': actual.subframe_names = ['unexpected']
    assert not module.same_box(actual, expected)


def test_readback_accepts_equivalent_quaternion_sign_without_changing_pose():
    actual, expected = fake_object(), fake_object()
    assert module.same_box(actual, expected)
    actual.primitive_poses[0].orientation.w = -1.
    assert module.same_box(actual, expected)


def test_equivalent_object_and_shape_pose_composition_is_not_a_geometry_change():
    actual, expected = fake_object(), fake_object()
    half = 2**-.5
    actual.pose.orientation.z, actual.pose.orientation.w = half, half
    actual.primitive_poses[0].position.x, actual.primitive_poses[0].position.y = 0., -.4
    actual.primitive_poses[0].orientation.z, actual.primitive_poses[0].orientation.w = -half, half
    assert module.same_box(actual, expected)
    actual.primitive_poses[0].position.y += .001
    assert not module.same_box(actual, expected)


def test_planning_frame_requires_explicit_model_fk_not_an_assumed_alias():
    actual, expected = fake_object(), fake_object()
    actual.header.frame_id = 'world'
    actual.primitive_poses[0].position.x += .2
    assert not module.same_box(actual, expected)
    base = SimpleNamespace(header=SimpleNamespace(frame_id='world'), pose=fake_object().pose)
    base.pose.position.x = .2
    assert module.same_box(actual, expected, base)
    base.pose.position.x += .001
    assert not module.same_box(actual, expected, base)


@pytest.mark.parametrize('field,value', [
    ('id', 'care_table'), ('id', 'piper_support_../table'),
    ('center_m', [0., 0., float('nan')]), ('center_m', [0., 0., float('inf')]),
    ('center_m', [True, 0., 0.]), ('center_m', ['0', 0., 0.]),
    ('dimensions_m', [0., .5, .1]), ('dimensions_m', [.6, -.5, .1]),
    ('dimensions_m', [.6, .5]), ('quaternion_xyzw', [0., 0., 0., 0.]),
    ('quaternion_xyzw', [0., 0., 0., 2.]), ('quaternion_xyzw', [0., 0., 0., float('nan')]),
])
def test_invalid_geometry_never_falls_back(field, value):
    data = example()
    data['objects'][0][field] = value
    with pytest.raises(ValueError):
        module.geometry(data)


@pytest.mark.parametrize('change', [
    {'frame_id': 'camera_link'}, {'schema': 'support_board_candidate_v1'},
    {'objects': []}, {'provenance': ''}, {'objects': [example()['objects'][0]] * 2},
])
def test_missing_explicit_frame_or_objects_rejected(change):
    data = {**example(), **change}
    with pytest.raises(ValueError):
        module.geometry(data)


@pytest.mark.parametrize('permission', [False, None, 'true', 1])
def test_unaccepted_geometry_cli_rejects_before_ros_import(tmp_path, permission):
    data = example()
    data['deployment_permitted'] = permission
    path = tmp_path / 'candidate.json'
    path.write_text(json.dumps(data))
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    result = subprocess.run([sys.executable, '-S', str(SCRIPT), 'apply', '--scene', str(path),
                             '--expected-sha256', digest], capture_output=True, text=True, timeout=5)
    assert result.returncode == 2
    assert 'not been accepted' in json.loads(result.stdout)['error']
    assert 'rclpy' not in result.stderr


def test_explicit_fixture_validates_without_ros_and_changed_file_rejected(tmp_path):
    data = example()
    data['deployment_permitted'] = True  # Test fixture only; never copied to a profile.
    path = tmp_path / 'fixture.json'
    path.write_text(json.dumps(data))
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    result = subprocess.run([sys.executable, '-S', str(SCRIPT), 'validate', '--scene', str(path),
                             '--expected-sha256', digest], capture_output=True, text=True, timeout=5)
    assert result.returncode == 0 and json.loads(result.stdout)['success']
    path.write_text(path.read_text() + '\n')
    with pytest.raises(ValueError, match='changed since startup'):
        module.load_scene(path, digest)


def function(name):
    source = ENTRY.read_text()
    start = source.index(name + '() {')
    return source[start:source.index('\n}\n', start) + 3]


@pytest.mark.parametrize('status', [0, 2, 124])
def test_startup_load_handshake_failure_stops_sequence(tmp_path, status):
    trace = tmp_path / 'trace'
    mock = '''
SUPPORT_SCENE_CONFIG=/explicit/accepted.json
SUPPORT_SCENE_SHA256=0123456789
LOG_DIR="$TEST_LOG_DIR"
P4_GRIPPER_TEST_ONLY=0
PIDS=()
fail() { printf '%s\\n' "$*" >&2; exit 1; }
env() { printf '%s\\n' "$*" >> "$TRACE"; return "$STATUS"; }
center_process_healthy() { return 0; }
start_group() { shift; "$@" > "$LOG_DIR/support_scene.log" 2>&1 & PIDS+=("$!"); }
'''
    result = subprocess.run(['bash', '-c', mock + function('apply_support_scene') +
                             '\napply_support_scene\nprintf READY'], capture_output=True,
                            env={**os.environ, 'TRACE': str(trace), 'STATUS': str(status),
                                 'TEST_LOG_DIR':str(tmp_path)}, timeout=5)
    assert result.returncode == (0 if status == 0 else 1)
    assert (b'READY' in result.stdout) == (status == 0)
    command = trace.read_text()
    assert 'apply --scene /explicit/accepted.json --expected-sha256 0123456789' in command
    assert '--report '+str(tmp_path/'support_scene.json') in command
    assert '--wait-for-services' in command


def test_original_gripper_only_no_arm_diagnostic_not_forced_through_arm_scene():
    code = '''
P4_GRIPPER_TEST_ONLY=1
ros2() { exit 99; }
env() { exit 99; }
'''
    result = subprocess.run(['bash', '-c', code + function('check_support_scene_config') +
                             function('apply_support_scene') +
                             '\ncheck_support_scene_config\napply_support_scene'], timeout=5)
    assert result.returncode == 0


@pytest.mark.parametrize('cause',['health','external_stop','operator'])
def test_parent_scene_wait_still_handles_health_external_stop_and_operator(tmp_path,cause):
    import time
    code=r'''
set -Eeuo pipefail
exec 9>"$FIXTURE_DIR/shell_trace"
BASH_XTRACEFD=9
set -x
P4_GRIPPER_TEST_ONLY=0
SUPPORT_SCENE_CONFIG=/synthetic/no_robot
SUPPORT_SCENE_SHA256=synthetic
LOG_DIR="$FIXTURE_DIR"
RUNTIME_SUPERVISOR_DIR="$FIXTURE_DIR"
PIDS=()
cleanup_fixture() {
  trap ':' TERM
  for pid in "${PIDS[@]}"; do kill -TERM -- "-$pid" 2>/dev/null || :; done
  # Match the original entry's second cleanup pass. A just-forked shell can
  # consume TERM before exec/setsid; the test must not leave its dummy sleep.
  sleep .1
  for pid in "${PIDS[@]}"; do kill -KILL -- "-$pid" 2>/dev/null || :; kill -KILL "$pid" 2>/dev/null || :; done
  wait || :
}
trap cleanup_fixture EXIT
trap 'exit 143' TERM
fail() { exit 71; }
health_calls=0
center_process_healthy() { health_calls=$((health_calls+1)); [[ "$CAUSE" != health || "$health_calls" -lt 3 ]]; }
start_group() { setsid sleep 30 > "$LOG_DIR/support_scene.log" 2>&1 & PIDS+=("$!"); printf '%s\n' "$!" > "$FIXTURE_DIR/child"; }
'''
    if cause=='external_stop':(tmp_path/'external_stop.json').write_text('{}')
    process=subprocess.Popen(['bash','-c',code+function('apply_support_scene')+'\napply_support_scene\necho READY'],
        stdout=subprocess.PIPE,stderr=subprocess.PIPE,env={**os.environ,'FIXTURE_DIR':str(tmp_path),'CAUSE':cause})
    try:
        deadline=time.monotonic()+2
        while not (tmp_path/'child').exists() and time.monotonic()<deadline:time.sleep(.02)
        assert (tmp_path/'child').exists()
        if cause=='operator':process.terminate()
        stdout,stderr=process.communicate(timeout=3)
        assert process.returncode==(143 if cause=='operator' else 71),(stdout,stderr)
        assert b'READY' not in stdout
    finally:
        if process.poll() is None:process.terminate();process.communicate(timeout=3)


def test_preflight_before_devices_and_geometry_ack_before_auto_start():
    source = ENTRY.read_text()
    body = source[source.index('\nvalidate_p4_mode\n'):]
    assert body.index('\ncheck_support_scene_config\n') < body.index('\nconfigure_can\n')
    assert body.index('\napply_support_scene\n') < body.index('\nrun_automatic_sequence\n')
    assert body.index('\napply_support_scene\n') < body.index('\n  run_p4_gripper_test\n')
    cmake = (PICK / 'CMakeLists.txt').read_text()
    assert 'scripts/apply_support_scene.py' in cmake and 'test/test_support_scene.py' in cmake
    assert os.access(SCRIPT, os.X_OK)


def test_helper_has_only_environment_services_and_no_output_or_remove_api():
    tree = ast.parse(SCRIPT.read_text())
    interfaces = [node.args[1].value for node in ast.walk(tree) if isinstance(node, ast.Call)
                  and isinstance(node.func, ast.Attribute) and node.func.attr == 'create_client']
    assert interfaces == ['/apply_planning_scene', '/get_planning_scene', '/compute_fk']
    assert not any(isinstance(node, ast.Attribute) and node.attr in ['create_publisher', 'REMOVE'] for node in ast.walk(tree))
    assert 'gazebo_msgs' not in SCRIPT.read_text() and 'piper_sdk' not in SCRIPT.read_text()


def installation_helpers():
    import math
    import xml.etree.ElementTree as ET
    path = PICK.parent / 'brain_robot_ball_pick/launch/cube_visual_search.launch.py'
    functions = [node for node in ast.parse(path.read_text()).body
                 if isinstance(node, ast.FunctionDef) and node.name in (
                     '_installation_mount_description', '_installation_scene_check')]
    assert len(functions) == 2
    namespace = {'math': math, 'ET': ET}
    exec(compile(ast.Module(body=functions, type_ignores=[]), str(path), 'exec'), namespace)
    return namespace


def test_external_mount_changes_only_world_to_base_not_arm_or_finger_geometry():
    import xml.etree.ElementTree as ET
    ns = installation_helpers()
    model = '''<robot name="synthetic"><link name="world"/><link name="base_link"/>
      <joint name="fixed_base_joint" type="fixed"><parent link="world"/><child link="base_link"/></joint>
      <link name="tool"><visual><geometry><box size=".01 .02 .03"/></geometry></visual></link>
      <joint name="joint1" type="revolute"><parent link="base_link"/><child link="tool"/>
      <origin xyz="0 0 .123"/><axis xyz="0 0 1"/><limit lower="-1" upper="1"/></joint></robot>'''
    root = ET.fromstring(ns['_installation_mount_description'](
        model, {'base_mount_height_above_white_table_m': .010}))
    fixed = root.find("joint[@name='fixed_base_joint']")
    assert [float(v) for v in fixed.find('origin').get('xyz').split()] == [0., 0., .010]
    fixed.remove(fixed.find('origin'))
    assert ET.tostring(root) == ET.tostring(ET.fromstring(model))


@pytest.mark.parametrize('height', [True, -.001, .051, float('nan'), float('inf'), '0.010'])
def test_invalid_external_mount_fails_before_launch(height):
    ns = installation_helpers()
    with pytest.raises(RuntimeError):
        ns['_installation_mount_description']('<robot/>',
            {'base_mount_height_above_white_table_m': height})


def test_effective_installation_and_table_are_one_pair_with_original_world_tops():
    import xml.etree.ElementTree as ET
    cfg = PICK.parent / 'brain_robot_ball_pick/config'
    reference = json.loads((cfg / 'kinematic_reference_real.json').read_text())
    support = json.loads((cfg / 'support_scene_real.json').read_text())
    ns = installation_helpers()
    ns['_installation_scene_check'](reference, support)
    height = reference['base_mount_height_above_white_table_m']
    assert height == .010
    expected = {'piper_support_white_table': .005, 'piper_support_checkerboard': .014}
    for item in support['objects']:
        top_world = height + item['center_m'][2] + item['dimensions_m'][2]/2
        assert abs(top_world - expected[item['id']]) < 1e-12
    assert support['upper_and_xy_padding_m'] == .005
    wrong = copy.deepcopy(support)
    wrong['objects'][1]['center_m'][2] -= .010
    with pytest.raises(RuntimeError):
        ns['_installation_scene_check'](reference, wrong)
    model = '''<robot><link name="world"/><link name="base_link"/>
      <joint name="fixed_base_joint" type="fixed"><parent link="world"/><child link="base_link"/></joint></robot>'''
    raised = ns['_installation_mount_description'](model, reference)
    with pytest.raises(RuntimeError):
        ns['_installation_mount_description'](raised, reference)


@pytest.mark.parametrize('signature', ['void AutomaticRgbApproach(', 'bool DepthApproachAndFreezeTerminal()'])
def test_approach_uses_feedback_pose_in_target_frame_not_unlabelled_model_root(signature):
    path = Path(os.environ.get('BRAIN_ROBOT_TEST_EXECUTOR_SOURCE',
                              str(PICK / 'src/grasp_lift_executor.cpp')))
    source = path.read_text()
    start = source.index(signature)
    opening = source.index('{', start)
    level = 1
    end = opening+1
    while level:
        level += (source[end] == '{') - (source[end] == '}')
        end += 1
    body = source[opening:end]
    assert 'MeasuredToolPoseInReference(*state, fk)' in body
    assert 'const auto & fk = state->getGlobalLinkTransform(end_effector_link_);' not in body
