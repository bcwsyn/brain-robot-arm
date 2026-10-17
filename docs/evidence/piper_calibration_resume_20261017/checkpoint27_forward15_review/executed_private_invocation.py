"""User-approved model-tip15mm + gradual localY-5deg; original MoveIt/adapter.

Not an autonomous grasp replacement. No close, model-tip vertical shift, return, disable,
TF/limit change, SDK movement or production-source edit.
"""
import ast, collections, copy, hashlib, json, os, signal, subprocess, sys, time
from pathlib import Path
from scipy.spatial.transform import Rotation
import cv2, numpy as np, rclpy, yaml
from cv_bridge import CvBridge
from rclpy.qos import qos_profile_sensor_data
from sensor_msgs.msg import JointState, Image
from trajectory_msgs.msg import JointTrajectory
from std_srvs.srv import Trigger
from piper_msgs.srv import Enable
from rcl_interfaces.srv import GetParameters
from moveit_msgs.srv import GetMotionPlan, GetStateValidity, GetCartesianPath, GetPositionFK
from moveit_msgs.msg import RobotState, Constraints, JointConstraint
from rosidl_runtime_py.convert import message_to_ordereddict

ROOT=Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).resolve().parent/'forward15_candidate'
ROOT.mkdir(exist_ok=False)
REPO=Path('/mnt/hgfs/ub');TOOLS=REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'
sys.path.insert(0,str(TOOLS))
from collect_static_rgbd import joint_positions, stamp_ns, settled_feedback
from review_calibration_sampling import checked_trajectory
ORIGINAL=REPO/'docs/evidence/piper_board_handeye_20261016/attempt01/run03'
helpers={'save','launch','wait','call','trigger','feedback','state','valid','plan','execute'}
defs=[n for n in ast.parse((ORIGINAL/'executed_sampler.py').read_text()).body if isinstance(n,ast.FunctionDef) and n.name in helpers]
assert len(defs)==len(helpers)
exec(compile(ast.fix_missing_locations(ast.Module(body=defs,type_ignores=[])), '<unchanged original invocation helpers>','exec'),globals())
task=Path('/home/johnwick/piper_ws/src/brain_robot_ball_pick/config/cube_task_real.yaml')
cfg=yaml.safe_load(task.read_text())['grasp_lift_executor']['ros__parameters']
NAMES=[f'joint{i}' for i in range(1,7)]
frozen_paths=[REPO/'brain_robot_arm/scripts/start_brain_robot_cube_real.sh',task,
 Path('/home/johnwick/piper_ws/src/brain_robot_ball_pick/launch/cube_visual_search.launch.py'),
 Path('/home/johnwick/piper_ws/src/brain_robot_pick_place/scripts/piper_jog_adapter.py'),
 Path('/home/johnwick/piper_ws/build/brain_robot_pick_place/grasp_lift_executor')]
before_hashes={str(f):hashlib.sha256(f.read_bytes()).hexdigest() for f in frozen_paths}
report={'operator_quote':'允许候选前移，停住观察（模型指尖保持高度前移15mm并逐渐局部Y-5deg，不闭爪抬升）',
 'scope':'approved model-tip forward15mm at constant base height with gradual tool-localY-5deg; then stop fully open, no close or lift',
 'events':[],'images':[],'paths':[],'error':None,'production_SHA_before':before_hashes,
 'gripper_commands':0,'hardware_disable_or_reset':False,'automatic_return':False}
jobs=[];latest=None;history=collections.deque(maxlen=4000);armed=False
camera_started=None;flow_error=None;last_rgb_receipt=None;image_phase='before'
image_counts=collections.Counter();bridge=CvBridge();began=time.monotonic()
def terminate_owned_invocation(signum, frame):
    raise KeyboardInterrupt('Owned invocation terminated')
signal.signal(signal.SIGTERM, terminate_owned_invocation)
def picture(msg):
    global last_rgb_receipt
    last_rgb_receipt=time.monotonic()
    if image_counts[image_phase]>=3:return
    stamp=stamp_ns(msg)
    if not 0 <= node.get_clock().now().nanoseconds-stamp <= 500_000_000:return
    ok,data=cv2.imencode('.png',bridge.imgmsg_to_cv2(msg,'bgr8'))
    if not ok:raise RuntimeError('Original RGB encode failed')
    path=ROOT/f'{image_phase}_{image_counts[image_phase]:02}.png'
    with path.open('xb') as f:f.write(data.tobytes())
    image_counts[image_phase]+=1
    report['images'].append({'phase':image_phase,'path':path.name,'stamp_ns':stamp,
       'latest_feedback_not_image_time':copy.deepcopy(latest),'sha256':hashlib.sha256(data.tobytes()).hexdigest()})
def fk(q):
    req=GetPositionFK.Request();req.header.frame_id='base_link';req.fk_link_names=[cfg['end_effector_link']];req.robot_state=state(q)
    r=call(GetPositionFK,'/compute_fk',req)
    assert r.error_code.val==1 and len(r.pose_stamped)==1
    return r.pose_stamped[0].pose
def xyz(p):return np.array([p.position.x,p.position.y,p.position.z])
def quat(p):return np.array([p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w])
rclpy.init();node=rclpy.create_node('authorized_model_tip15_localY_minus5_original_tools')
node.create_subscription(JointState,'/joint_states_feedback',feedback,qos_profile_sensor_data)
node.create_subscription(Image,'/camera/color/image_raw',picture,qos_profile_sensor_data)
trajectory=node.create_publisher(JointTrajectory,'/brain_robot_grasp/arm_trajectory',10)
try:
    sdk=json.loads((ROOT.parent/'candidate_before_sdk.json').read_text());ss=[s for s in sdk['samples'] if s['fresh_after_passive_connection']]
    assert ss and all(ss[-1]['enabled'])
    # Do not add a private SDK single-speed gate to the original motion path.
    # Preserve its contradictory nonzero speed/constant-position evidence;
    # original fresh driver feedback and settled_feedback(3s) below remain mandatory.
    report['passive_before_latest']=ss[-1]
    launch('driver',['/usr/bin/python3','-c',"import sys;sys.path.append('/home/johnwick/.local/lib/python3.10/site-packages');from piper.piper_ctrl_single_node import main;main()",
      '--ros-args','--log-level','WARN','-p','can_port:=can0','-p','auto_enable:=false','-p','p4_gentle_gripper:=true','-p','gripper_exist:=true',
      '-r','joint_states_single:=/joint_states','-r','joint_ctrl_single:=/joint_commands'])
    launch('original_nodes',['/usr/bin/python3',str(ORIGINAL/'executed_launch.py')])
    wait(lambda:latest is not None and time.time()-latest['epoch']<.5 and latest['gap_m'] is not None,20,'fresh actual feedback')
    wait(lambda:settled_feedback(history,latest['q'],latest['stamp_ns'],3.),12,'original settled start')
    center=np.array(latest['q']);opening=latest['gap_m'];report['actual_start']=copy.deepcopy(latest)
    assert max(abs(center-np.array(ss[-1]['q_driver_rad'])))<.03,'Pose changed since reviewed RGB'
    assert opening>=.095,'Existing fully open state changed; no gripper command authorized'
    params=call(GetParameters,'/move_group/get_parameters',GetParameters.Request(names=['allow_trajectory_execution','robot_description']))
    assert not params.values[0].bool_value
    report['model_SHA256']=hashlib.sha256(params.values[1].string_value.encode()).hexdigest()
    assert report['model_SHA256']=='0b41516e87e9bafd2a1e9b2821666ac1f24e5641131b8062134520aae0326d82'
    report['start_validity']=valid(center);assert report['start_validity']['valid']
    start=fk(center);target=copy.deepcopy(start)
    # User-approved orientation candidate; retain the same model-tip goal at each step.
    radial=xyz(start);radial[2]=0;radial/=np.linalg.norm(radial);delta=.015*radial
    offset=np.array([0.,0.,cfg['gripper_tip_offset_m']])
    start_rotation=Rotation.from_quat(quat(start)).as_matrix()
    start_tip=xyz(start)+start_rotation@offset
    waypoints=[]
    for alpha in [.2,.4,.6,.8,1.]:
        rotation=start_rotation@Rotation.from_euler('y',-5.*alpha,degrees=True).as_matrix()
        origin=start_tip+alpha*delta-rotation@offset
        pose=copy.deepcopy(start);pose.position.x,pose.position.y,pose.position.z=map(float,origin)
        pose.orientation.x,pose.orientation.y,pose.orientation.z,pose.orientation.w=map(float,Rotation.from_matrix(rotation).as_quat())
        waypoints.append(pose)
    target=waypoints[-1]
    report['requested_model_tip_delta_base_m']=delta.tolist()
    report['approved_tool_localY_rotation_deg']=-5.
    report['model_tip_is_not_new_physical_TCP_calibration']=True
    req=GetCartesianPath.Request();req.header.frame_id='base_link';req.group_name='arm';req.link_name=cfg['end_effector_link']
    req.start_state=state(center);req.max_step=.005;req.jump_threshold=0.;req.avoid_collisions=True;req.waypoints=waypoints
    reply=call(GetCartesianPath,'/compute_cartesian_path',req);save('original_cartesian_response.json',message_to_ordereddict(reply))
    assert reply.error_code.val==1 and reply.fraction>=.995,'Original complete Cartesian plan failed'
    t=reply.solution.joint_trajectory;assert len(t.points)>=2
    order=[list(t.joint_names).index(n) for n in NAMES];goal=np.array([t.points[-1].positions[i] for i in order])
    validation=checked_trajectory(list(t.joint_names),[list(p.positions) for p in t.points],center,goal,cfg)
    endpoint=fk(goal);assert np.linalg.norm(xyz(endpoint)-xyz(target))<1e-4
    assert abs(float(np.dot(quat(endpoint),quat(target))))>1-1e-8
    report['goal_validity']=valid(goal);assert report['goal_validity']['valid']
    times=[p.time_from_start.sec+p.time_from_start.nanosec/1e9 for p in t.points]
    assert times[-1]>0 and all(b>a for a,b in zip(times,times[1:]))
    for point,seconds in zip(t.points,times):
        ns=round(seconds*50*1e9);point.time_from_start.sec=ns//10**9;point.time_from_start.nanosec=ns%10**9
        point.velocities=[v/50 for v in point.velocities];point.accelerations=[v/2500 for v in point.accelerations]
    report['requested_delta_base_m']=delta.tolist();report['start_pose']=message_to_ordereddict(start);report['target_pose']=message_to_ordereddict(target)
    report['paths'].append({'label':'model_tip15_localY_minus5','trajectory':message_to_ordereddict(t),'goal_q':goal.tolist(),'validation':validation,'timing_scale':50})
    save('planning_before_motion.json',report)
    print('FORWARD_COMPLETE_PLAN',json.dumps({'fraction':reply.fraction,'delta_base_m':delta.tolist(),'points':len(t.points),'duration_s':times[-1]*50}),flush=True)
    # Reuse the original one-key RGB-D startup order; not an altered sensor config.
    launch('depth',['ros2','launch','astra_camera','astra.launch.py'])
    wait(lambda:'SENSOR_DEPTH is started' in (ROOT/'depth.log').read_text(errors='replace'),10,'original Astra depth startup')
    launch('color',['/opt/ros/humble/lib/image_tools/cam2image','--ros-args','-p','burger_mode:=false','-p','device_id:=0',
      '-p','frequency:=5.0','-p','width:=320','-p','height:=240','-p','frame_id:=camera_color_optical_frame','-r','image:=/camera/color/image_raw'])
    wait(lambda:image_counts['before']>=3,15,'three original pre-move RGB frames')
    enabled=call(Enable,'/enable_srv',Enable.Request(enable_request=True))
    assert enabled.enable_response,'Original driver joint-control handoff failed'
    trigger('/piper_jog_adapter/enable_motion');trigger('/piper_jog_adapter/arm');armed=True
    assert time.time()-latest['epoch']<.5 and max(abs(np.array(latest['q'])-center))<=.001,'Start changed; no old path'
    image_phase='during';execute(t,goal,'model_tip15_localY_minus5')
    wait(lambda:settled_feedback(history,latest['q'],latest['stamp_ns'],3.),12,'original settled arrival')
    report['arrived_feedback']=copy.deepcopy(latest);actual=fk(np.array(latest['q']))
    report['actual_FK_delta_base_m']=(xyz(actual)-xyz(start)).tolist();report['arrived_pose']=message_to_ordereddict(actual)
    actual_tip=xyz(actual)+Rotation.from_quat(quat(actual)).as_matrix()@offset
    report['actual_model_tip_delta_base_m']=(actual_tip-start_tip).tolist()
    report['actual_tool_rotation_magnitude_deg']=float((Rotation.from_quat(quat(start)).inv()*Rotation.from_quat(quat(actual))).magnitude()*180/np.pi)
    report['completed_original_feedback_tolerance']=True
    report['physical_motion_observed_in_feedback']=float(np.linalg.norm(xyz(actual)-xyz(start)))>.001
    image_phase='after';wait(lambda:image_counts['after']>=3,8,'three original after-move RGB frames')
    trigger('/piper_jog_adapter/disarm');armed=False
except BaseException as exc:
    report['error']=repr(exc);print('FORWARD_STOP',repr(exc),flush=True)
finally:
    if armed:
        try:trigger('/piper_jog_adapter/disarm');armed=False
        except BaseException as exc:report['events'].append({'software_disarm_error':repr(exc)})
    for name,proc,f in reversed(jobs):
        if proc.poll() is None:
            os.killpg(proc.pid,signal.SIGINT)
            try:proc.wait(timeout=2)
            except subprocess.TimeoutExpired:os.killpg(proc.pid,signal.SIGKILL);proc.wait(timeout=2)
        f.close();report['events'].append({'source':name,'exit_code':proc.returncode})
    report['all_owned_sources_exited']=all(proc.poll() is not None for _,proc,_ in jobs)
    report['final_feedback']=latest;report['elapsed_s']=time.monotonic()-began
    report['production_SHA_after']={str(f):hashlib.sha256(f.read_bytes()).hexdigest() for f in frozen_paths}
    assert report['production_SHA_after']==before_hashes
    save('execution.json',report);node.destroy_node()
    if rclpy.ok():rclpy.shutdown()
print(json.dumps({'completed_original_tolerance':report.get('completed_original_feedback_tolerance',False),
 'motion_observed':report.get('physical_motion_observed_in_feedback',False),'error':report['error'],
 'all_owned_sources_exited':report['all_owned_sources_exited']}),flush=True)
raise SystemExit(0 if report.get('physical_motion_observed_in_feedback') and report['error'] is None else 2)
