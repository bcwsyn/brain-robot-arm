"""Offline positive-example check. No ROS, hardware or production writes."""
from pathlib import Path
import hashlib
import json
import cv2
import numpy as np
import yaml

repo=Path('/mnt/hgfs/ub')
root=Path(__file__).resolve().parent
e=repo/'docs/evidence/piper_calibration_resume_20261017/checkpoint28_good_pose_close_lift'
cfgpath=Path('/home/johnwick/piper_ws/src/brain_robot_ball_pick/config/cube_detector.yaml')
cfg=yaml.safe_load(cfgpath.read_text())['cube_detector']['ros__parameters']
results=[]
for name in ['before_close_good_pose.png','after_close.png','after_lift.png']:
    p=e/name; im=cv2.imread(str(p)); assert im is not None
    hsv=cv2.cvtColor(im,cv2.COLOR_BGR2HSV)
    mask=cv2.inRange(hsv,np.array([cfg['hue_low_1'],cfg['saturation_min'],cfg['value_min']]),np.array([cfg['hue_high_1'],255,255]))
    k=np.ones((cfg['morphology_kernel'],cfg['morphology_kernel']),np.uint8)
    mask=cv2.morphologyEx(mask,cv2.MORPH_OPEN,k)
    mask=cv2.morphologyEx(mask,cv2.MORPH_CLOSE,k)
    contours,_=cv2.findContours(mask,cv2.RETR_EXTERNAL,cv2.CHAIN_APPROX_SIMPLE)
    largest=max(contours,key=cv2.contourArea)
    x,y,w,h=cv2.boundingRect(largest);height,width=im.shape[:2]
    results.append({'image':name,'sha256':hashlib.sha256(p.read_bytes()).hexdigest(),
      'size_wh':[width,height],'image_center_xy':[width/2,height/2],
      'largest_purple_bbox_xywh':[x,y,w,h],
      'image_center_in_bbox':x<=width/2<=x+w and y<=height/2<=y+h,
      'image_center_in_contour':cv2.pointPolygonTest(largest,(width/2,height/2),False)>=0,
      'image_center_HSV':hsv[height//2,width//2].tolist()})
report={'offline_only':True,'device_opened':False,'ROS_initialized':False,
 'production_changed':False,'operator_confirmed_success':'已离桌并稳定夹住',
 'detector_config_sha256':hashlib.sha256(cfgpath.read_bytes()).hexdigest(),
 'records':results,
 'conclusion':'Observed successful grasp is incompatible with using raw image-center inclusion as a universal physical jaw-capture criterion.',
 'limitations':['HSV replay alone is not the full deployed detector or exact-frame diagnostic replay.',
                'This proves a necessary-center condition mismatch; it does not validate any replacement TCP, transformed center or generic capture region.',
                'Historical locked 3D point is not reused: earlier closing moved the cube.']}
(root/'success_rgb_review.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
