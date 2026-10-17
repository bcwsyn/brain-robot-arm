"""Isolated planning review only. No CAN, driver, adapter, or execution client."""
from pathlib import Path
import os,sys,subprocess,signal,resource,time,json,hashlib
import numpy as np,yaml,rclpy
from scipy.spatial.transform import Rotation
from sensor_msgs.msg import JointState
from geometry_msgs.msg import Pose
from moveit_msgs.msg import RobotState,PlanningSceneComponents
from moveit_msgs.srv import GetCartesianPath,GetPlanningScene
from rcl_interfaces.srv import GetParameters
from rosidl_runtime_py.convert import message_to_ordereddict

assert os.environ.get('ROS_DOMAIN_ID')=='78'
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
r=Path(__file__).resolve().parent;repo=Path('/mnt/hgfs/ub')
sys.path.insert(0,str(repo/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'))
from review_calibration_sampling import checked_trajectory
review=json.loads((r/'review_forward15.json').read_text());q0=np.array(review['actual_snapshot']['q_driver_rad'])
params=yaml.safe_load(Path('/home/johnwick/piper_ws/src/brain_robot_ball_pick/config/cube_task_real.yaml').read_text())['grasp_lift_executor']['ros__parameters']
model_sha=review['model_sha256'];names=['joint'+str(i) for i in range(1,7)]
start=np.array(review['start_matrix']);delta=np.array(review['requested_horizontal_delta_base_m']);offset=np.array([0.,0.,params['gripper_tip_offset_m']]);tip0=start[:3,3]+start[:3,:3]@offset
log=(r/'isolated_moveit.log').open('xb')
proc=subprocess.Popen(['ros2','launch',str(repo/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test/review_terminal_depth_plan.launch.py')],stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
report={'read_only_planning':True,'ROS_DOMAIN_ID':78,'physical_execution':False,'no_driver_adapter_or_CAN':True,'records':[],'error':None}
rclpy.init();node=rclpy.create_node('readonly_forward15_review')
state=RobotState();state.joint_state.name=names+['joint7','joint8'];state.joint_state.position=q0.tolist()+[.04975,-.04975]
pub=node.create_publisher(JointState,'/joint_states',10)
def heartbeat():
 state.joint_state.header.stamp=node.get_clock().now().to_msg();pub.publish(state.joint_state)
node.create_timer(.05,heartbeat)
def call(kind,path,request):
 c=node.create_client(kind,path)
 try:
  end=time.monotonic()+20
  while time.monotonic()<end and not c.service_is_ready():rclpy.spin_once(node,timeout_sec=.05)
  assert c.service_is_ready(),path
  f=c.call_async(request);end=time.monotonic()+12
  while time.monotonic()<end and not f.done():rclpy.spin_once(node,timeout_sec=.05)
  assert f.done() and f.result() is not None,path
  return f.result()
 finally:node.destroy_client(c)
try:
 fields=['allow_trajectory_execution','robot_description']+[f'robot_description_planning.joint_limits.joint{i}.{k}_position' for i in range(1,7) for k in ['min','max']]
 ans=call(GetParameters,'/move_group/get_parameters',GetParameters.Request(names=fields))
 assert ans.values[0].type==1 and ans.values[0].bool_value is False
 assert hashlib.sha256(ans.values[1].string_value.encode()).hexdigest()==model_sha
 limits=[x.double_value for x in ans.values[2:]];expected=[v for pair in zip(params['real_trajectory_joint_min'],params['real_trajectory_joint_max']) for v in pair]
 assert np.max(np.abs(np.array(limits)-expected))<1e-12
 report['model_sha256_verified']=model_sha;report['original_12_joint_bounds_verified']=limits;report['allow_trajectory_execution']=False
 req=GetPlanningScene.Request();req.components.components=PlanningSceneComponents.WORLD_OBJECT_NAMES|PlanningSceneComponents.WORLD_OBJECT_GEOMETRY|PlanningSceneComponents.OCTOMAP
 scene=call(GetPlanningScene,'/get_planning_scene',req).scene
 report['scene']={'world_ids':[x.id for x in scene.world.collision_objects],'octomap_bytes':len(scene.world.octomap.octomap.data),'actual_environment_verified':False}
 for label,degrees in [('fixed_attitude15',0.),('model_tip15_with_gradual_localY_minus5',-5.)]:
  req=GetCartesianPath.Request();req.header.frame_id='base_link';req.group_name='arm';req.link_name=params['end_effector_link'];req.start_state=state;req.max_step=.005;req.jump_threshold=0.;req.avoid_collisions=True
  waypoints=[]
  for alpha in [.2,.4,.6,.8,1.]:
   rot=start[:3,:3]@Rotation.from_euler('y',degrees*alpha,degrees=True).as_matrix();origin=tip0+alpha*delta-rot@offset
   p=Pose();p.position.x,p.position.y,p.position.z=map(float,origin);qt=Rotation.from_matrix(rot).as_quat();p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w=map(float,qt);waypoints.append(p)
  req.waypoints=waypoints;heartbeat();answer=call(GetCartesianPath,'/compute_cartesian_path',req)
  row={'label':label,'orientation_change_approved':degrees==0,'request':message_to_ordereddict(req),'response':message_to_ordereddict(answer)}
  if answer.fraction>=.995 and answer.error_code.val==1:
   t=answer.solution.joint_trajectory;order=[list(t.joint_names).index(n) for n in names];goal=np.array([t.points[-1].positions[j] for j in order]);row['validation']=checked_trajectory(list(t.joint_names),[list(p.positions) for p in t.points],q0,goal,params)
  report['records'].append(row)
except BaseException as e:report['error']=repr(e)
finally:
 node.destroy_node()
 if rclpy.ok():rclpy.shutdown()
 if proc.poll() is None:
  os.killpg(proc.pid,signal.SIGINT)
  try:proc.wait(timeout=5)
  except subprocess.TimeoutExpired:os.killpg(proc.pid,signal.SIGKILL);proc.wait(timeout=2)
 log.close();report['launch_parent_exit_code']=proc.returncode;report['launch_parent_terminal']=proc.poll() is not None
 (r/'moveit_forward15_review.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n')
print(json.dumps({'error':report['error'],'records':[{'label':x['label'],'fraction':x['response']['fraction'],'error_code':x['response']['error_code'],'bounds_passed':x.get('validation',{}).get('task_limits_passed')} for x in report['records']],'launch_parent_exit':proc.returncode},ensure_ascii=False))
raise SystemExit(0 if report['error'] is None else 2)
