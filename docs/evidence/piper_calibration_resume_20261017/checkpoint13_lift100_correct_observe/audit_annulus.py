"""One saved-frame ROI audit only; never changes selection, gates or calibration."""
import json,sys,hashlib
from pathlib import Path
import cv2,numpy as np
ROOT=Path(__file__).resolve().parent
TOOLS=Path('/mnt/hgfs/ub/brain_robot_arm/piper_ws/src/brain_robot_pick_place/test')
sys.path.insert(0,str(TOOLS))
from calibration_p0_quality import table_mask,points_from_mask,fit_plane
from review_depth_registration import read_config,calibration,color_mask
from review_pair_sampling import selected_pixels
from estimate_calibration_cube_center import frame_hypotheses

bundle=ROOT/'corrected_default_observe.rkPkO3/A_portable_all60'
capture=bundle/'capture';row=json.loads((capture/'observer.jsonl').read_text().splitlines()[0])
for r in row['images'].values():r['path']=str(capture/r['path'])
p=read_config(bundle/'detector_config.yaml');camera=calibration(p)
h=frame_hypotheses(row,p,camera,[.029])
rgb=cv2.imread(row['images']['rgb']['path']);depth=cv2.imread(row['images']['depth']['path'],cv2.IMREAD_UNCHANGED)
info=row['latest']['/camera/depth/camera_info'];K=np.asarray(info['k']).reshape(3,3)
selected,projected,_,_=selected_pixels(rgb,depth,info,p,camera)
mask,_=color_mask(rgb,p);valid=(depth>0)&(depth*.001>=p['min_depth_m'])&(depth*.001<=p['max_depth_m'])
annulus=table_mask(projected,valid,mask,h['rgb_bbox_xywh'])
yy,xx=np.where(annulus);pixels=projected[yy,xx];points=points_from_mask(depth,K,annulus)
x,y,w,ht=h['rgb_bbox_xywh'];cx=x+w/2;cy=y+ht/2
parts={'full':np.ones(len(points),bool),'left':pixels[:,0]<cx,'right':pixels[:,0]>=cx,
       'upper':pixels[:,1]<cy,'lower':pixels[:,1]>=cy}
result={'diagnostic_only':True,'original_selection_or_threshold_changed':False,'snapshot':row['snapshot'],
    'raw_sha256':{k:r['sha256'] for k,r in row['images'].items()},'subregions':{},
    'caution':'Subregions diagnose heterogeneity; do not select a preferred region to accept this A or fit calibration.'}
primary=None
for label,keep in parts.items():
    cloud=points[keep]
    fit=fit_plane(cloud[::max(1,len(cloud)//4000)])
    residual=(cloud-fit['origin'])@fit['normal'];inside=np.abs(residual)<=.002
    result['subregions'][label]={'native_points':len(cloud),'support_within_original2mm':float(inside.mean()),
        'normal_depth':fit['normal'].tolist(),'origin_depth_m':fit['origin'].tolist(),
        'absolute_residual_p50_p90_mm':(np.quantile(np.abs(residual),[.5,.9])*1000).tolist()}
    if label=='full':primary=(fit,residual,inside)
fit,residual,inside=primary
intensity=np.mean(rgb[pixels[:,1],pixels[:,0]],axis=1)
result['brightness_association_not_causation']={}
for label,keep in [('dark_lt70',intensity<70),('bright_gt160',intensity>160)]:
    result['brightness_association_not_causation'][label]={'native_points':int(keep.sum()),
        'primary2mm_support':float(inside[keep].mean()) if keep.any() else None,
        'signed_residual_median_mm':float(np.median(residual[keep])*1000) if keep.any() else None}
outlier=points[~inside]
if len(outlier)>=100:
    other=fit_plane(outlier[::max(1,len(outlier)//4000)])
    result['secondary_outlier_plane']={'support_within2mm':float((np.abs((outlier-other['origin'])@other['normal'])<=.002).mean()),
        'normal_depth':other['normal'].tolist(),'origin_depth_m':other['origin'].tolist(),
        'normal_angle_to_primary_deg':float(np.degrees(np.arccos(np.clip(abs(other['normal']@fit['normal']),0,1)))),
        'secondary_origin_signed_distance_to_primary_mm':float((other['origin']-fit['origin'])@fit['normal']*1000)}
witness=rgb.copy();witness[pixels[:,1],pixels[:,0]]=(255,0,255)
witness[pixels[inside,1],pixels[inside,0]]=(255,255,0)
assert cv2.imwrite(str(ROOT/'annulus_primary_support.png'),witness)
with (ROOT/'annulus_audit.json').open('x') as f:json.dump(result,f,indent=2,allow_nan=False)
print(json.dumps(result))
