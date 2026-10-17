"""Reuse original planning helpers against saved actual q; never execute."""
import ast, copy, hashlib, json, os, signal, subprocess, sys, time
from pathlib import Path
import numpy as np, rclpy, yaml
from rcl_interfaces.srv import GetParameters
from moveit_msgs.srv import GetMotionPlan, GetStateValidity, GetCartesianPath, GetPositionFK
from moveit_msgs.msg import RobotState, Constraints, JointConstraint
from rosidl_runtime_py.convert import message_to_ordereddict

assert os.environ.get('ROS_DOMAIN_ID') == '78'
ROOT = Path(__file__).resolve().parent
REPO = Path('/mnt/hgfs/ub')
sys.path.insert(0, str(REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'))
from review_calibration_sampling import checked_trajectory
original = REPO/'docs/evidence/piper_board_handeye_20261016/attempt01/run03/executed_sampler.py'
names = {'save', 'launch', 'wait', 'call', 'state', 'valid', 'plan'}
defs = [n for n in ast.parse(original.read_text()).body
        if isinstance(n, ast.FunctionDef) and n.name in names]
assert {n.name for n in defs} == names
exec(compile(ast.fix_missing_locations(ast.Module(body=defs, type_ignores=[])),
             '<unchanged original planning helpers>', 'exec'), globals())
profile = yaml.safe_load(Path('/home/johnwick/piper_ws/src/brain_robot_ball_pick/config/cube_task_real.yaml').read_text())
cfg = profile['grasp_lift_executor']['ros__parameters']
sdk = json.loads((ROOT/'sdk.json').read_text())
fresh = [r for r in sdk['samples'] if r['fresh_after_passive_connection']]
assert fresh
snapshot = fresh[-1]
center = np.asarray(snapshot['q_driver_rad'])
opening = snapshot['gripper_mm']*.001
NAMES = [f'joint{i}' for i in range(1, 7)]
goal = np.asarray(profile['visual_search_controller']['ros__parameters']['observe_joint_positions'])
report = {'scope': 'saved-feedback snapshot planning only: +baseZ100mm then configured observation',
          'CAN_accessed': False, 'motion_authorized': False,
          'driver_or_adapter_started': False, 'command_publishers_created': False,
          'original_helper_SHA256': hashlib.sha256(original.read_bytes()).hexdigest(),
          'saved_start_feedback': snapshot, 'configured_observation_q': goal.tolist(),
          'sdk_full_window_static_passed': sdk['quality']['static_three_seconds_and_thirty_samples'],
          'events': [], 'paths': [], 'error': None,
          'limitation': 'Self/model collision only; actual cube/table sweep clearance unverified. Not execution admission.'}
jobs = []
camera_started = None
flow_error = None
last_rgb_receipt = None
began = time.monotonic()
rclpy.init()
node = rclpy.create_node('retreat_snapshot_plan_NO_EXECUTION')
try:
    launch('planning_nodes', ['/usr/bin/python3', str(ROOT/'plan_only_nodes.py')])
    p = call(GetParameters, '/move_group/get_parameters', GetParameters.Request(
        names=['allow_trajectory_execution', 'robot_description']))
    assert not p.values[0].bool_value
    report['MoveIt_execution_disabled'] = True
    report['model_SHA256'] = hashlib.sha256(p.values[1].string_value.encode()).hexdigest()
    assert report['model_SHA256'] == '0b41516e87e9bafd2a1e9b2821666ac1f24e5641131b8062134520aae0326d82'
    report['start_validity'] = valid(center)
    assert report['start_validity']['valid']
    req = GetPositionFK.Request()
    req.header.frame_id = 'base_link'
    req.fk_link_names = [cfg['end_effector_link']]
    req.robot_state = state(center)
    fk = call(GetPositionFK, '/compute_fk', req)
    assert fk.error_code.val == 1
    target = copy.deepcopy(fk.pose_stamped[0].pose)
    report['start_pose'] = message_to_ordereddict(target)
    target.position.z += .100
    req = GetCartesianPath.Request()
    req.header.frame_id = 'base_link'
    req.start_state = state(center)
    req.group_name = 'arm'
    req.link_name = cfg['end_effector_link']
    req.max_step = .005
    req.jump_threshold = 0.
    req.avoid_collisions = True
    req.waypoints = [target]
    a = call(GetCartesianPath, '/compute_cartesian_path', req)
    report['cartesian_response'] = message_to_ordereddict(a)
    assert a.error_code.val == 1 and a.fraction >= .995
    t = a.solution.joint_trajectory
    order = [list(t.joint_names).index(n) for n in NAMES]
    raised = np.array([t.points[-1].positions[i] for i in order])
    report['lift_validation'] = checked_trajectory(list(t.joint_names),
        [list(p.positions) for p in t.points], center, raised, cfg)
    plan(raised, goal, 'raised_to_configured_observation_NO_EXECUTION')
    report['both_plans_passed_original_task_bounds'] = True
except BaseException as exc:
    report['error'] = repr(exc)
finally:
    for name, proc, stream in reversed(jobs):
        if proc.poll() is None:
            os.killpg(proc.pid, signal.SIGINT)
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                os.killpg(proc.pid, signal.SIGKILL)
                proc.wait(timeout=2)
        stream.close()
        report['events'].append({'source': name, 'returncode': proc.returncode})
    report['all_owned_sources_exited'] = all(p.poll() is not None for _, p, _ in jobs)
    report['elapsed_s'] = time.monotonic()-began
    save('retreat_plan_only.json', report)
    node.destroy_node()
    if rclpy.ok():
        rclpy.shutdown()
print(json.dumps({'error': report['error'], 'elapsed_s': report['elapsed_s'],
    'both_plans_passed': report.get('both_plans_passed_original_task_bounds', False),
    'all_owned_sources_exited': report['all_owned_sources_exited']}), flush=True)
raise SystemExit(0 if report['error'] is None else 2)
