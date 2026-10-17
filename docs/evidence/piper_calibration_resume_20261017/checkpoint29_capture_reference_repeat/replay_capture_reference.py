"""Actual detector RGB-contour replay in domain78; uniform depth is SYNTHETIC.

Verifies reference coverage only, not depth, target localization or grasp.
No device, driver, TF or motion interfaces.
"""
import json,os,signal,subprocess,sys,time
from pathlib import Path
import cv2,numpy as np,rclpy
from cv_bridge import CvBridge
from rclpy.qos import qos_profile_sensor_data
from sensor_msgs.msg import Image,CameraInfo
from diagnostic_msgs.msg import DiagnosticArray
from rosidl_runtime_py.convert import message_to_ordereddict

assert os.environ.get('ROS_DOMAIN_ID')=='78'
root=Path(__file__).resolve().parent
out=root/(sys.argv[1] if len(sys.argv)>1 else 'isolated_reference_replay_final');out.mkdir(exist_ok=False)
repo=Path('/mnt/hgfs/ub')
evidence=repo/'docs/evidence/piper_calibration_resume_20261017/checkpoint28_good_pose_close_lift'
binary='/home/johnwick/piper_ws/build/brain_robot_pick_place/cup_detector_node'
config='/home/johnwick/piper_ws/src/brain_robot_ball_pick/config/cube_detector.yaml'
report={'isolated_domain':78,'hardware_opened':False,'robot_interfaces_used':False,
        'depth_input':'SYNTHETIC uniform 500mm image 640x400; not a retained/measured depth frame. Zero-depth attempt hit existing registration early-return.',
        'intrinsics_input':'SYNTHETIC positive K used only to exercise the color-mask branch; no metric claim',
        'actual_RGB_sources':[],'observations':[],'error':None}
log=(out/'detector.log').open('x')
p=subprocess.Popen([binary,'--ros-args','--log-level','WARN','-r','__node:=cube_detector','--params-file',config],
                   stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
rclpy.init();node=rclpy.create_node('isolated_capture_reference_rgb_replay')
bridge=CvBridge();rows=[]
node.create_subscription(DiagnosticArray,'/brain_robot_vision/rgbd_observation',
                         lambda m:rows.append(message_to_ordereddict(m)),10)
rgb=node.create_publisher(Image,'/camera/color/image_raw',10)
depth=node.create_publisher(Image,'/camera/depth/image_raw',10)
info=node.create_publisher(CameraInfo,'/camera/depth/camera_info',10)
def spin(seconds):
    end=time.monotonic()+seconds
    while time.monotonic()<end:rclpy.spin_once(node,timeout_sec=.02)
try:
    spin(3)
    assert all(x.get_subscription_count()==1 for x in [rgb,depth,info])
    assert not any(any(w in name for w in ['piper','move_group','servo','grasp_lift']) for name in node.get_node_names())
    for name in ['before_close_good_pose.png','after_close.png','after_lift.png']:
        image=cv2.imread(str(evidence/name)); assert image is not None
        report['actual_RGB_sources'].append(str(evidence/name))
        start=len(rows)
        for _ in range(6):
            stamp=node.get_clock().now().to_msg()
            a=bridge.cv2_to_imgmsg(image,'bgr8');a.header.stamp=stamp;a.header.frame_id='camera_color_optical_frame'
            b=bridge.cv2_to_imgmsg(np.full((400,640),500,np.uint16),'16UC1');b.header.stamp=stamp;b.header.frame_id='camera_depth_optical_frame'
            c=CameraInfo();c.header=b.header;c.width=640;c.height=400;c.k=[400.,0.,320.,0.,400.,200.,0.,0.,1.]
            info.publish(c);rgb.publish(a);depth.publish(b);spin(.35)
        observed=rows[start:]; assert observed,'No atomic observation from actual detector'
        last=observed[-1];values={v['key']:v['value'] for v in last['status'][0]['values']}
        report['observations'].append({'RGB':name,'message_count':len(observed),'last_atomic_observation':last})
        if name=='before_close_good_pose.png':
            assert values['color_center_covered']=='0','Pre-close observation centre unexpectedly covered'
            assert values['capture_reference_covered']=='1','Actual pre-close reference not covered'
            assert abs(float(values['capture_reference_u'])-.5375)<1e-9
            assert abs(float(values['capture_reference_v'])-.825)<1e-9
        # After closing, fingers can occlude the reference. This prerequisite
        # is not invoked during close/lift: keep actual fields, do not require 1.
except BaseException as exc:report['error']=repr(exc)
finally:
    node.destroy_node();rclpy.shutdown()
    if p.poll() is None:
        os.killpg(p.pid,signal.SIGINT)
        try:p.wait(timeout=3)
        except subprocess.TimeoutExpired:os.killpg(p.pid,signal.SIGKILL);p.wait(timeout=3)
    log.close();report['detector_exitcode']=p.returncode
    report['all_atomic_observations']=rows
    (out/'assessment.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps({'error':report['error'],'positive_examples':len(report['observations']),'detector_exitcode':p.returncode}))
raise SystemExit(0 if report['error'] is None else 2)
