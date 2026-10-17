"""Fixed evidence analysis. No ROS, device, CAN, or production writes."""
import json, hashlib, tarfile
from pathlib import Path
import cv2
import numpy as np
import yaml

ROOT = Path('/mnt/hgfs/ub')
E = ROOT/'docs/evidence/piper_calibration_resume_20261017'
P = E/'checkpoint25_confirmed_shallow_grasp'
R = Path('/home/johnwick/brain_robot_logs/current_grasp_attempt_20261017.CMLFnB')
hashfile = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
config = ROOT/'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/config/cube_detector.yaml'
c = yaml.safe_load(config.read_text())['cube_detector']['ros__parameters']
image_paths = [E/'checkpoint23_forward_microadjust'/n for n in
               ['before_rgb.png','first_effective_5mm_rgb.png','second_effective_5mm_rgb.png']]
image_paths += [P/n for n in ['before_this_trial.png','after_additional5mm.png','before_close.png',
                              'after_close.png','before_lift.png','after_lift.png']]
records = []
for p in image_paths:
    im = cv2.imread(str(p))
    assert im is not None and im.shape[:2] == (240, 320)
    hsv = cv2.cvtColor(im, cv2.COLOR_BGR2HSV)
    mask = cv2.inRange(hsv, np.array([c['hue_low_1'],c['saturation_min'],c['value_min']]),
                       np.array([c['hue_high_1'],255,255]))
    contours, _ = cv2.findContours(mask,cv2.RETR_EXTERNAL,cv2.CHAIN_APPROX_SIMPLE)
    contour = max(contours,key=cv2.contourArea)
    m = cv2.moments(contour)
    (cx,cy),size,angle = cv2.minAreaRect(contour)
    records.append({'image':str(p.relative_to(ROOT)),'sha256':hashfile(p),
      'centroid_px':[m['m10']/m['m00'],m['m01']/m['m00']],
      'bbox_xywh':list(cv2.boundingRect(contour)), 'contour_area_px2':cv2.contourArea(contour),
      'minimum_rectangle_size_px':list(size),'minimum_rectangle_angle_deg':angle,
      'center_pixel_in_purple_mask':bool(mask[120,160])})
board = []
for a,b in [('before_close.png','after_close.png'),('before_lift.png','after_lift.png')]:
    gx = cv2.cvtColor(cv2.imread(str(P/a)),cv2.COLOR_BGR2GRAY)
    gy = cv2.cvtColor(cv2.imread(str(P/b)),cv2.COLOR_BGR2GRAY)
    mask = np.zeros_like(gx);mask[8:108,8:312] = 255
    corners = cv2.goodFeaturesToTrack(gx,80,.02,8,mask=mask,blockSize=5)
    assert corners is not None and len(corners) >= 4
    v,ok,_ = cv2.calcOpticalFlowPyrLK(gx,gy,corners,None,winSize=(21,21),maxLevel=3)
    u = corners[ok.ravel()==1,0];v = v[ok.ravel()==1,0]
    H,inlier = cv2.findHomography(u,v,cv2.RANSAC,1.5)
    assert H is not None
    good = inlier.ravel().astype(bool)
    err = np.linalg.norm(cv2.perspectiveTransform(u[good,None,:],H)[:,0]-v[good],axis=1)
    board.append({'images':[a,b],'roi_xyxy':[8,8,312,108],'features':len(corners),
      'tracked':len(u),'inliers':int(good.sum()),
      'flow_median_px':np.median(v[good]-u[good],axis=0).tolist(),
      'homography_residual_px_median_max':[float(np.median(err)),float(err.max())],
      'homography':H.tolist()})
with tarfile.open(P/'runtime_originals.tar.gz','r:gz') as archive:
    index_bytes = archive.extractfile('close_capture/frames.jsonl').read()
if (R/'close_capture/frames.jsonl').exists():
    assert index_bytes == (R/'close_capture/frames.jsonl').read_bytes()
rows = [json.loads(x) for x in index_bytes.decode().splitlines() if x.strip()]
selected = [x for x in rows if x.get('kind')=='rgb' and
    1792217622 <= x.get('epoch',0) <= 1792217645 and x.get('latest_feedback_not_image_time')]
q = np.array([[x['latest_feedback_not_image_time']['positions']['joint'+str(j)]
              for j in range(1,7)] for x in selected])
gap = np.array([x['latest_feedback_not_image_time']['positions']['gripper'] for x in selected])
byname = {Path(x['image']).name:x for x in records}
delta_close = np.array(byname['after_close.png']['centroid_px'])-byname['before_close.png']['centroid_px']
delta_lift = np.array(byname['after_lift.png']['centroid_px'])-byname['before_lift.png']['centroid_px']
closure_angle = byname['after_close.png']['minimum_rectangle_angle_deg']-byname['before_close.png']['minimum_rectangle_angle_deg']
assert 20 < abs(closure_angle) < 30
assert np.max(np.ptp(q,axis=0)) == 0
assert np.linalg.norm(board[0]['flow_median_px']) < 1
assert np.linalg.norm(delta_close) > 15 and np.linalg.norm(delta_lift) < 2
report = {
 'scope':'fixed original images and already-recorded feedback; no new device observation',
 'schema_version':1, 'opencv_version':cv2.__version__,
 'configuration':{'path':str(config.relative_to(ROOT)),'sha256':hashfile(config),
   'HSV':{k:c[k] for k in ['hue_low_1','hue_high_1','saturation_min','value_min']}},
 'images':records,'board_checks':board,
 'closure_feedback':{'index_path':str(R/'close_capture/frames.jsonl'),
   'index_sha256':hashlib.sha256(index_bytes).hexdigest(),
   'index_reproducible_archive_member':'runtime_originals.tar.gz:close_capture/frames.jsonl',
   'RGB_count':len(selected),'epoch_first_last':[selected[0]['epoch'],selected[-1]['epoch']],
   'q_peak_to_peak_rad':np.ptp(q,axis=0).tolist(),'gap_m_min_max':[float(gap.min()),float(gap.max())],
   'association':'latest feedback only, not image-time synchronized joints'},
 'summary':{'closure_centroid_delta_px':delta_close.tolist(),
   'closure_centroid_distance_px':float(np.linalg.norm(delta_close)),
   'closure_minimum_rectangle_angle_difference_deg':closure_angle,
   'lift_centroid_delta_px':delta_lift.tolist(),
   'lift_centroid_distance_px':float(np.linalg.norm(delta_lift)),
   'position_during_close_not_preserved':True,
   'cube_supported_by_gripper_during_lift_consistent_with_operator_confirmation':True,
   'actual_extra_forward_mm_to_deeper_grip':None,
   'actual_grip_depth_mm':None},
 'limits':[
  'Minimal largest-purple-contour analysis is not the full production cube detector or a new gate.',
  'Rectangle angle difference measures visible silhouette, not calibrated 3D yaw.',
  'Pixel centroid shift alone does not determine 3D cube displacement or grip depth.',
  'The upper ROI has few background features; its fit is local evidence, not scene-wide certainty.',
  'Latest-feedback association is not exact image-stamp FK; q constancy and local background together support the inference.',
  'These witnesses do not permit adoption of new TF/TCP, changing final gates, or an unapproved motion.',
  'Do not combine the moved cube after closure with old calibration A as an unmoved pair.'
 ], 'diagnostic_total_elapsed_s':None,
}
print(json.dumps(report,ensure_ascii=False,indent=2))
