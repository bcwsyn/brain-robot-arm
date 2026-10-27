#!/usr/bin/env python3
"""Offline depth-support review; never emits a 3D grasp centre or control command."""
import argparse
import hashlib
import json
from pathlib import Path

import cv2
import numpy as np

from review_depth_registration import read_config, calibration, project_measured


def depth_statistics(values):
    data = np.asarray(values, dtype=float)
    data = data[np.isfinite(data) & (data > 0)]
    if data.size == 0:
        return {'count': 0, 'median_surface_z_m': None, 'p10_p90_m': None}
    return {'count': int(data.size), 'median_surface_z_m': float(np.median(data)),
            'p10_p90_m': np.quantile(data, [.1, .9]).tolist()}


def region_statistics(uv, pixels, valid, depth_m, bounds):
    x1, y1, x2, y2 = bounds
    chosen = valid & (uv[..., 0] >= x1) & (uv[..., 0] < x2) & (
        uv[..., 1] >= y1) & (uv[..., 1] < y2)
    result = depth_statistics(depth_m[chosen])
    # Several depth pixels can project into one RGB pixel; report both counts.
    result['unique_projected_rgb_pixels'] = int(len(np.unique(pixels[chosen], axis=0)))
    return result


def review(observations, boxes_file, config, output):
    if output.exists():
        raise FileExistsError(output)
    p = read_config(config)
    c = calibration(p)
    distortion = np.array(p['color_distortion'])
    detections = json.loads(boxes_file.read_text())
    by_source = {row['source']: row for row in detections['rows']}
    output.mkdir(parents=True)
    rows = []
    for line in observations.read_text().splitlines():
        obs = json.loads(line)
        rgb_path = Path(obs['images']['rgb']['path'])
        depth_path = Path(obs['images']['depth']['path'])
        rgb, depth = cv2.imread(str(rgb_path)), cv2.imread(str(depth_path), cv2.IMREAD_UNCHANGED)
        det = by_source[str(rgb_path)]
        if hashlib.sha256(rgb_path.read_bytes()).hexdigest() != det['sha256']:
            raise ValueError('Detection and original RGB differ')
        if hashlib.sha256(depth_path.read_bytes()).hexdigest() != obs['images']['depth']['sha256']:
            raise ValueError('Depth source hash changed')
        if depth.dtype != np.uint16 or depth.ndim != 2:
            raise ValueError('Expected unchanged 16-bit millimetre depth')
        info = obs['latest']['/camera/depth/camera_info']
        if int(info['stamp_ns']) != obs['stamps_ns']['depth']:
            raise ValueError('Depth/Info not same frame')
        kd = np.array(info['k']).reshape(3, 3)
        if any(abs(d) > 1e-9 for d in info['d']):
            raise ValueError('Original pinhole helper cannot silently ignore depth distortion')
        uv, pixels, valid = project_measured(depth, kd, c, rgb.shape[1::-1], p, distortion)
        row = {'rgb': str(rgb_path), 'stamps_ns': obs['stamps_ns'], 'boxes': [],
               'depth_info': info, 'configuration_at_capture_verified': False}
        overlay = rgb.copy()
        for box in det['boxes']:
            x1, y1, x2, y2 = box
            if not 0 <= x1 < x2 <= rgb.shape[1] or not 0 <= y1 < y2 <= rgb.shape[0]:
                raise ValueError('Invalid image-space detection box')
            in_box = valid & (uv[..., 0] >= x1) & (uv[..., 0] < x2) & (
                uv[..., 1] >= y1) & (uv[..., 1] < y2)
            # Diagnostic interior only, not a silhouette or a qualified object mask.
            dx, dy = .2*(x2-x1), .2*(y2-y1)
            body = in_box & (uv[..., 0] >= x1+dx) & (uv[..., 0] < x2-dx) & (
                uv[..., 1] >= y1+dy) & (uv[..., 1] < y2-dy)
            bands = {}
            for name, low, high in [('upper', .2, .4), ('middle', .4, .6), ('lower', .6, .8)]:
                bands[name] = region_statistics(uv, pixels, valid, depth*.001,
                    [x1+dx, y1+low*(y2-y1), x2-dx, y1+high*(y2-y1)])
            row['boxes'].append(dict(xyxy=box, projected_depth=depth_statistics(depth[in_box]*.001),
                                     interior_depth=depth_statistics(depth[body]*.001), image_bands=bands))
            points = pixels[body]
            z = depth[body]*.001
            colors = (cv2.applyColorMap(np.clip((z-.1)/.9*255, 0, 255).astype(np.uint8),
                                       cv2.COLORMAP_TURBO).reshape(-1, 3)
                      if len(z) else np.empty((0, 3), dtype=np.uint8))
            for pixel, color in zip(points[::4], colors[::4]):
                cv2.circle(overlay, tuple(map(int, pixel)), 1, tuple(map(int, color)), -1)
            cv2.rectangle(overlay, (round(x1), round(y1)), (round(x2), round(y2)), (0,255,0), 1)
        cv2.imwrite(str(output/f'{len(rows):03}_projection.png'), overlay)
        rows.append(row)
    report = dict(config=str(config), config_sha256=hashlib.sha256(config.read_bytes()).hexdigest(),
                  model_sha256=detections['weights_sha256'], rows=rows,
                  hardware_access=False, production_changed=False, grasp_center=None,
                  limitations=['Surface depths are not cup centre, diameter or grasp height',
                               'Detection interior is not a segmented cup mask',
                               'Current config used as a hypothesis; capture-time match and exact TF not yet verified'])
    (output/'review.json').write_text(json.dumps(report, indent=2))
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('observations', type=Path)
    parser.add_argument('boxes', type=Path)
    parser.add_argument('config', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = review(args.observations, args.boxes, args.config, args.output)
    print(json.dumps({'frames': len(result['rows']), 'depth': [r['boxes'] for r in result['rows']]}))
