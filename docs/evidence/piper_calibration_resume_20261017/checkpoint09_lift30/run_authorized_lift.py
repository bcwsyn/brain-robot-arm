"""Single authorized +base Z 30mm invocation of existing MoveIt/adapter tools.

Not an autonomous grasp algorithm. No gripper command, return, hardware disable,
ResetPiper, camera extrinsic edit, or production source modification.
"""
import ast, collections, copy, hashlib, json, os, signal, subprocess, sys, time
from pathlib import Path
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

ROOT=Path(__file__).resolve().parent; REPO=Path('/mnt/hgfs/ub')
TOOLS=REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'
sys.path.insert(0,str(TOOLS))
from collect_static_rgbd import joint_positions, stamp_ns, settled_feedback
from collect_calibration_p0 import read_can, healthy_window
from collect_calibration_sdk import summarize
from review_calibration_sampling import checked_trajectory
ORIGINAL=REPO/'docs/evidence/piper_board_handeye_20261016/attempt01/run03'
helpers={'save','launch','wait','call','trigger','feedback','state','valid','plan','execute'}
defs=[n for n in ast.parse((ORIGINAL/'executed_sampler.py').read_text()).body
      if isinstance(n,ast.FunctionDef) and n.name in helpers]
assert len(defs)==len(helpers)
exec(compile(ast.fix_missing_locations(ast.Module(body=defs,type_ignores=[])),
             '<unchanged original MoveIt/adapter invocation helpers>','exec'),globals())
cfg=yaml.safe_load(Path('/home/johnwick/piper_ws/src/brain_robot_ball_pick/config/cube_task_real.yaml').read_text())['grasp_lift_executor']['ros__parameters']
NAMES=[f'joint{i}' for i in range(1,7)]
freeze=json.loads(Path('/home/johnwick/brain_robot_logs/calibration_stop_ack_fix_20261017.Bc4RuM/B_capture/source_SHA_after.json').read_text())
report={'operator_quote':'允许仅抬升30mm','scope':'current actual FK +base Z 0.030m, unchanged orientation and gripper; no return',
        'events':[],'paths':[],'images':[],'error':None,'gripper_commands':0,
        'reset_or_hardware_disable':False,'automatic_return':False,'new_autonomous_grasp_success':False,
        'prelift_pair03_sealed_commit':'485632c','postlift_not_to_pair_with_old_A':True}
jobs=[];latest=None;history=collections.deque(maxlen=4000);armed=False
camera_started=None;flow_error=None;last_rgb_receipt=None;image_phase='before';image_counts=collections.Counter()
bridge=CvBridge();began=time.monotonic()

def picture(msg):
    global last_rgb_receipt
    last_rgb_receipt=time.monotonic()
    if image_phase not in ('before','after') or image_counts[image_phase]>=5:return
    try:
        stamp=stamp_ns(msg);now=node.get_clock().now().nanoseconds
        if not 0 <= now-stamp <= 500_000_000:return
        frame=bridge.imgmsg_to_cv2(msg,'bgr8');index=image_counts[image_phase]+1
        path=ROOT/f'{image_phase}_{index:02}.png'
        ok,data=cv2.imencode('.png',frame)
        if not ok:raise RuntimeError('RGB encode failed')
        with path.open('xb') as stream:stream.write(data.tobytes())
        image_counts[image_phase]+=1
        report['images'].append({'phase':image_phase,'path':path.name,'stamp_ns':str(stamp),
             'frame':msg.header.frame_id,'sha256':hashlib.sha256(data.tobytes()).hexdigest(),
             'actual_feedback':copy.deepcopy(latest)})
    except Exception as exc:report['events'].append({'image_error':repr(exc)})

def fk(q):
    req=GetPositionFK.Request();req.header.frame_id='base_link'
    req.fk_link_names=[cfg['end_effector_link']];req.robot_state=state(q)
    reply=call(GetPositionFK,'/compute_fk',req)
    if reply.error_code.val!=1 or len(reply.pose_stamped)!=1:raise RuntimeError('FK failed')
    return reply.pose_stamped[0].pose

def xyz(p):return np.array([p.position.x,p.position.y,p.position.z])
def quat(p):return np.array([p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w])

rclpy.init();node=rclpy.create_node('authorized_pair03_single_lift30')
node.create_subscription(JointState,'/joint_states_feedback',feedback,qos_profile_sensor_data)
node.create_subscription(Image,'/camera/color/image_raw',picture,qos_profile_sensor_data)
trajectory=node.create_publisher(JointTrajectory,'/brain_robot_grasp/arm_trajectory',10)
try:
    hashes={p:hashlib.sha256(Path(p).read_bytes()).hexdigest() for p in freeze}
    assert hashes==freeze;save('production_SHA_before.json',hashes)
    sdk=json.loads((ROOT/'sdk_before_escalated.json').read_text());ss=sdk['samples'];windows=[]
    for i in range(len(ss)):
        for j in range(i+30,len(ss)+1):
            part=ss[i:j]
            if all(r['fresh_after_passive_connection'] for r in part) and summarize(part)['static_three_seconds_and_thirty_samples']:
                windows.append({'indices':[i,j],'quality':summarize(part)})
    assert windows,'No existing original static SDK window'
    report['original_sdk_static_slice']=max(windows,key=lambda w:w['indices'][1]-w['indices'][0])
    measured=[s for s in ss if s['fresh_after_passive_connection']][-1]
    assert all(measured['enabled'])
    a=read_can();time.sleep(.2);b=read_can();save('can_before.json',{'before':a,'after':b});assert healthy_window(a,b)
    launch('driver',['/usr/bin/python3','-c',"import sys;sys.path.append('/home/johnwick/.local/lib/python3.10/site-packages');from piper.piper_ctrl_single_node import main;main()",
        '--ros-args','--log-level','WARN','-p','can_port:=can0','-p','auto_enable:=false',
        '-p','p4_gentle_gripper:=true','-p','gripper_exist:=true',
        '-r','joint_states_single:=/joint_states','-r','joint_ctrl_single:=/joint_commands'])
    launch('original_nodes',['/usr/bin/python3',str(ORIGINAL/'executed_launch.py')])
    launch('bag',['ros2','bag','record','-o',str(ROOT/'motion_bag'),'/joint_states_feedback','/joint_commands',
        '/brain_robot_grasp/arm_trajectory','/brain_robot_grasp/gripper_command','/brain_robot_control/adapter_armed','/arm_status'])
    wait(lambda:latest is not None and time.time()-latest['epoch']<.5 and latest['gap_m'] is not None,20,'fresh actual feedback')
    wait(lambda:settled_feedback(history,latest['q'],latest['stamp_ns'],3.),12,'original settled start')
    center=np.asarray(latest['q']);opening=latest['gap_m'];report['actual_start']=copy.deepcopy(latest)
    response=call(GetParameters,'/move_group/get_parameters',GetParameters.Request(names=['allow_trajectory_execution','robot_description']))
    assert not response.values[0].bool_value
    report['model_SHA256']=hashlib.sha256(response.values[1].string_value.encode()).hexdigest()
    assert report['model_SHA256']=='0b41516e87e9bafd2a1e9b2821666ac1f24e5641131b8062134520aae0326d82'
    report['start_validity']=valid(center);assert report['start_validity']['valid']
    start_pose=fk(center);target=copy.deepcopy(start_pose);target.position.z+=.030
    req=GetCartesianPath.Request();req.header.frame_id='base_link';req.group_name='arm'
    req.link_name=cfg['end_effector_link'];req.start_state=state(center);req.max_step=.005
    req.jump_threshold=0.;req.avoid_collisions=True;req.waypoints=[target]
    reply=call(GetCartesianPath,'/compute_cartesian_path',req)
    save('original_cartesian_response.json',message_to_ordereddict(reply))
    assert reply.error_code.val==1 and reply.fraction>=.995,'Original Cartesian path incomplete'
    t=reply.solution.joint_trajectory;assert len(t.points)>=2
    order=[list(t.joint_names).index(n) for n in NAMES]
    goal=np.array([t.points[-1].positions[i] for i in order])
    validation=checked_trajectory(list(t.joint_names),[list(p.positions) for p in t.points],center,goal,cfg)
    endpoint=fk(goal);report['requested_delta_base_m']=[0.,0.,.030]
    report['start_pose']=message_to_ordereddict(start_pose);report['goal_pose']=message_to_ordereddict(target)
    report['planned_delta_base_m']=(xyz(endpoint)-xyz(start_pose)).tolist()
    assert np.linalg.norm(xyz(endpoint)-xyz(target))<1e-4
    assert abs(float(np.dot(quat(endpoint),quat(target))))>1.-1e-8
    report['goal_validity']=valid(goal);assert report['goal_validity']['valid']
    # Preserve every Cartesian point. Slow its MoveIt timing, never replace its
    # geometry with a joint-space endpoint plan. No production retimer change.
    times=[p.time_from_start.sec+p.time_from_start.nanosec/1e9 for p in t.points]
    assert all(b>a for a,b in zip(times,times[1:])) and times[-1]>0,'Invalid original timing'
    for p,seconds in zip(t.points,times):
        ns=round(seconds*50.*1e9);p.time_from_start.sec=ns//10**9;p.time_from_start.nanosec=ns%10**9
        p.velocities=[v/50. for v in p.velocities];p.accelerations=[v/2500. for v in p.accelerations]
    report['paths'].append({'label':'base_Z_plus30mm','validation':validation,'time_scale':50,
         'trajectory':message_to_ordereddict(t),'goal_q':goal.tolist(),'duration_s':times[-1]*50.})
    save('planning_before_motion.json',report)
    print('LIFT_COMPLETE_PLAN',json.dumps({'fraction':reply.fraction,'points':len(t.points),
          'delta_m':report['planned_delta_base_m'],'duration_s':times[-1]*50.}),flush=True)
    launch('depth',['ros2','launch','astra_camera','astra.launch.py'])
    wait(lambda:'SENSOR_DEPTH is started' in (ROOT/'depth.log').read_text(errors='replace'),10,'original camera startup')
    launch('color',['/opt/ros/humble/lib/image_tools/cam2image','--ros-args','-p','burger_mode:=false',
        '-p','device_id:=0','-p','frequency:=5.0','-p','width:=320','-p','height:=240',
        '-p','frame_id:=camera_color_optical_frame','-r','image:=/camera/color/image_raw'])
    wait(lambda:image_counts['before']>=5,15,'five original pre-lift RGB witnesses')
    result=call(Enable,'/enable_srv',Enable.Request(enable_request=True));assert result.enable_response
    trigger('/piper_jog_adapter/enable_motion');trigger('/piper_jog_adapter/arm');armed=True
    assert time.time()-latest['epoch']<.5 and max(abs(a-b) for a,b in zip(latest['q'],center))<=.001,'Actual start changed; no stale path'
    image_phase='during';execute(t,goal,'base_Z_plus30mm')
    wait(lambda:settled_feedback(history,latest['q'],latest['stamp_ns'],3.),12,'original settled arrival')
    report['arrived_feedback']=copy.deepcopy(latest)
    actual=fk(np.asarray(latest['q']));report['arrived_pose']=message_to_ordereddict(actual)
    report['actual_FK_delta_base_m']=(xyz(actual)-xyz(start_pose)).tolist()
    report['lift_trajectory_completed_original_tolerance']=True
    image_phase='after';wait(lambda:image_counts['after']>=5,8,'five original after-lift RGB witnesses')
    trigger('/piper_jog_adapter/disarm');armed=False
except BaseException as exc:
    report['error']=repr(exc);print('LIFT_STOP',repr(exc),flush=True)
finally:
    if armed:
        try:trigger('/piper_jog_adapter/disarm');armed=False
        except BaseException as exc:report['events'].append({'software_disarm_error':repr(exc)})
    for name,p,f in reversed(jobs):
        if p.poll() is None:
            os.killpg(p.pid,signal.SIGINT)
            try:p.wait(timeout=2)
            except subprocess.TimeoutExpired:os.killpg(p.pid,signal.SIGKILL);p.wait(timeout=2)
        f.close();report['events'].append({'source':name,'exit_code':p.returncode})
    report['all_owned_sources_exited']=all(p.poll() is not None for _,p,_ in jobs)
    report['final_received_feedback']=latest;report['elapsed_s']=time.monotonic()-began
    save('can_after.json',read_can());save('production_SHA_after.json',{p:hashlib.sha256(Path(p).read_bytes()).hexdigest() for p in freeze})
    save('execution.json',report);node.destroy_node()
    if rclpy.ok():rclpy.shutdown()
print(json.dumps({'completed':report.get('lift_trajectory_completed_original_tolerance',False),
      'error':report['error'],'all_exited':report['all_owned_sources_exited']}),flush=True)
raise SystemExit(0 if report.get('lift_trajectory_completed_original_tolerance') and report['error'] is None else 2)
