#!/usr/bin/env python3
"""Offline upright-cup upper section/table candidates, not motion targets."""
import argparse
import json
from pathlib import Path
import sys

import cv2
import numpy as np

from review_depth_registration import read_config, calibration, project_measured

SIM_SCRIPTS = Path(__file__).resolve().parents[5]/'simulation_cup/src/brain_robot_pick_place/scripts'
sys.path.insert(0, str(SIM_SCRIPTS))
from cup_width_estimation import _fit_circle


def transform_matrix(record):
    q = np.asarray(record['quaternion_xyzw'], dtype=float)
    if q.shape != (4,) or not np.isfinite(q).all() or abs(np.linalg.norm(q)-1) > 1e-5:
        raise ValueError('Invalid recorded quaternion')
    x,y,z,w = q
    rotation = np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],
                         [2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],
                         [2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])
    return rotation, np.asarray(record['translation'], dtype=float)


def table_plane(points):
    data = np.asarray(points)
    if len(data) < 100:
        raise ValueError('Insufficient table observations')
    rng = np.random.default_rng(20261023)
    sample = data[rng.choice(len(data), min(len(data),4000), replace=False)]
    best = None
    for _ in range(160):
        tri = sample[rng.choice(len(sample),3,replace=False)]
        a = np.column_stack((tri[:,:2], np.ones(3)))
        if np.linalg.cond(a) > 1e5:
            continue
        plane = np.linalg.solve(a,tri[:,2])
        if np.linalg.norm(plane[:2]) > np.tan(np.deg2rad(10)):
            continue
        residual = np.abs(sample[:,2]-np.column_stack((sample[:,:2],np.ones(len(sample))))@plane)
        count = int((residual < .003).sum())
        if best is None or count > best[0]:
            best = (count,plane)
    if best is None or best[0] < 100:
        raise ValueError('No supported approximately horizontal table')
    plane = best[1]
    a = np.column_stack((data[:,:2],np.ones(len(data))))
    selected = np.abs(data[:,2]-a@plane) < .003
    plane = np.linalg.lstsq(a[selected],data[selected,2],rcond=None)[0]
    return dict(z_equals_ax_by_c=plane.tolist(), support=int(selected.sum()),
                residual_p90_m=float(np.quantile(np.abs(data[selected,2]-a[selected]@plane),.9)))


def upper_circle(points):
    cloud = np.asarray(points)
    if len(cloud) < 100:
        raise ValueError('Upper section depth insufficient')
    hull = cv2.convexHull(cloud[:,:2].astype(np.float32))
    distance = np.array([cv2.pointPolygonTest(hull,tuple(map(float,p)),True) for p in cloud[:,:2]])
    edge = cloud[(distance >= -.00001)&(distance < .0015)]
    if len(edge) < 60:
        raise ValueError('Upper boundary lacks observed points')
    fit = _fit_circle(edge[:,:2])
    return dict(center_base_m=[*fit.center_xy_m,float(np.median(cloud[:,2]))],
                diameter_m=fit.diameter_m, sigma_m=fit.sigma_m,
                support=fit.support_count, observed_boundary_points=len(edge),
                residual_p90_m=fit.residual_p90_m, arc_rad=fit.arc_rad)


def analyze(root, config, output):
    if output.exists():
        raise FileExistsError(output)
    p = read_config(config); c = calibration(p)
    tf = {r['rgb']:r for r in json.loads((root/'recorded_camera_tf_filtered.json').read_text())['queries']}
    boxes = {r['source']:r['boxes'][0] for r in json.loads((root/'ros_rgbd_probe/cup_boxes_v2.json').read_text())['rows']}
    rows = []
    for line in (root/'ros_rgbd_probe/observer.jsonl').read_text().splitlines():
        obs = json.loads(line); rgb = obs['images']['rgb']['path']
        d = cv2.imread(obs['images']['depth']['path'],cv2.IMREAD_UNCHANGED)
        kd = np.array(obs['latest']['/camera/depth/camera_info']['k']).reshape(3,3)
        uv, pixels, valid = project_measured(d,kd,c,(320,240),p,np.array(p['color_distortion']))
        yy,xx = np.mgrid[:d.shape[0],:d.shape[1]]; z = d*.001
        camera = np.stack(((xx-kd[0,2])*z/kd[0,0],(yy-kd[1,2])*z/kd[1,1],z),axis=-1)
        rotation,origin = transform_matrix(tf[rgb]['transforms']['depth'])
        world = camera@rotation.T+origin
        x1,y1,x2,y2 = boxes[rgb]
        inside = valid&(uv[...,0]>=x1)&(uv[...,0]<x2)&(uv[...,1]>=y1)&(uv[...,1]<y2)
        points = world[inside]
        row = dict(rgb=rgb,grasp_center=None)
        if len(points) == 0:
            row['rejected'] = 'No observed object depth'
            rows.append(row)
            continue
        top = float(np.quantile(points[:,2],.75))
        row['observed_upper_surface_z_m'] = top
        try:
            upper = points[np.abs(points[:,2]-top)<.004]
            row['upper_candidate'] = upper_circle(upper)
        except ValueError as error:
            row['upper_rejected'] = str(error)
        try:
            row['table_candidate'] = table_plane(world[valid&~inside&(world[...,2]<top-.04)])
        except ValueError as error:
            row['table_rejected'] = str(error)
        if 'upper_candidate' in row and 'table_candidate' in row:
            center = np.array(row['upper_candidate']['center_base_m'])
            a,b,k = row['table_candidate']['z_equals_ax_by_c']
            row['observed_top_above_plane_m'] = float(center[2]-(a*center[0]+b*center[1]+k))
        rows.append(row)
    report = dict(rows=rows,hardware_access=False,production_changed=False,
                  limitations=['Upper boundary is not validated body diameter',
                               'Assumes upright cup; largest horizontal plane is only a table candidate',
                               'No grasp centre emitted; silhouette and independent size checks still required'])
    output.write_text(json.dumps(report,indent=2))
    return report


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('root',type=Path);parser.add_argument('config',type=Path);parser.add_argument('output',type=Path)
    args=parser.parse_args()
    print(json.dumps(analyze(args.root,args.config,args.output)))
