"""Shared measured-face fitter: offline review and AUTO1 use identical geometry.

Pure geometry only: no ROS, TF, robot feedback or device access. A supported
nominal-square hypothesis is NOT an accepted calibration or physical contact.
"""
import cv2
import numpy as np
from scipy.optimize import least_squares


def cube_center_from_face(face_center, outward_normal, edge_m):
    """Only valid for an identified physical face CENTER, not any surface sample."""
    point, normal = np.asarray(face_center, float), np.asarray(outward_normal, float)
    if point.shape != (3,) or normal.shape != (3,) or not np.isfinite(point).all() or not np.isfinite(normal).all():
        raise ValueError('Expected finite 3D face center and outward normal')
    norm = np.linalg.norm(normal)
    if not np.isfinite(edge_m) or edge_m <= 0 or norm < 1e-12:
        raise ValueError('Invalid cube edge or face normal')
    return (point - float(edge_m) / 2 * normal / norm).tolist()


def fit_plane(points, threshold_m=.002, seed=17):
    points = np.asarray(points, dtype=float)
    if (points.ndim != 2 or points.shape[1] != 3 or len(points) < 100 or
            not np.isfinite(points).all() or not .0005 <= threshold_m <= .004):
        raise ValueError('At least 100 finite measured points and explicit 0.5..4mm plane threshold required')
    rng = np.random.default_rng(seed)
    best, best_error = np.zeros(len(points), bool), np.inf
    for _ in range(256):
        a, b, c = points[rng.choice(len(points), 3, replace=False)]
        normal = np.cross(b - a, c - a)
        length = np.linalg.norm(normal)
        if length < 1e-8:
            continue
        normal /= length
        distances = np.abs((points - a) @ normal)
        inside = distances <= threshold_m
        error = float(np.median(distances[inside])) if inside.any() else np.inf
        if inside.sum() > best.sum() or (inside.sum() == best.sum() and error < best_error):
            best, best_error = inside, error
    if best.sum() < 100:
        raise ValueError('No supported plane; never fabricate a face normal')
    for _ in range(4):
        origin = points[best].mean(axis=0)
        _, singular, vectors = np.linalg.svd(points[best] - origin, full_matrices=False)
        if singular[1] < .005:
            raise ValueError('Degenerate line/point support cannot define a face')
        normal = vectors[2]
        next_inside = np.abs((points - origin) @ normal) <= threshold_m
        if next_inside.sum() < 100:
            raise ValueError('Refined plane lost measured support')
        if np.array_equal(next_inside, best):
            break
        best = next_inside
    origin = points[best].mean(axis=0)
    _, singular, vectors = np.linalg.svd(points[best] - origin, full_matrices=False)
    normal = vectors[2]
    if normal @ origin > 0:
        normal = -normal  # outward visible normal points towards optical origin
    axis0 = vectors[0]
    axes = np.vstack((axis0, np.cross(normal, axis0)))
    distances = np.abs((points[best] - origin) @ normal)
    return {'origin': origin, 'normal': normal, 'axes': axes, 'inliers': best,
            'rms_m': float(np.sqrt(np.mean(distances ** 2))),
            'p95_m': float(np.quantile(distances, .95)),
            'singular_values_m': singular.tolist(), 'threshold_m': threshold_m}


def square_hypothesis(points, edge_m, threshold_m=.002):
    if not np.isfinite(edge_m) or not .01 <= edge_m <= .10:
        raise ValueError('Explicit nominal edge 10..100mm required; not a caliper measurement')
    plane = fit_plane(points, threshold_m)
    if np.mean(plane['inliers']) < .6:
        raise ValueError('No dominant face: less than 60% measured plane support')
    uv = (points[plane['inliers']] - plane['origin']) @ plane['axes'].T
    rect = cv2.minAreaRect(uv.astype(np.float32))
    measured_sides = np.array(rect[1], dtype=float)
    if np.any(measured_sides < .8 * edge_m) or np.any(measured_sides > 1.2 * edge_m):
        raise ValueError('Measured face extent inconsistent with complete nominal square')
    hull = cv2.convexHull(uv.astype(np.float32)).reshape(-1, 2).astype(float)
    fill = cv2.contourArea(hull.astype(np.float32)) / np.prod(measured_sides)
    if fill < .7:
        raise ValueError('Incomplete face hull; no center extrapolation across missing support')
    angle = np.radians(rect[2])
    initial = np.r_[rect[0], angle]

    def boundary_residual(parameters):
        center, theta = parameters[:2], parameters[2]
        rotation = np.array([[np.cos(theta), -np.sin(theta)],
                             [np.sin(theta), np.cos(theta)]])
        local = (hull - center) @ rotation
        # Each hull vertex supports a measured square boundary, not a filled
        # interior pixel. Its signed distance to the nearest edge is explicit.
        return np.max(np.abs(local), axis=1) - edge_m / 2.

    bound_center = .2 * edge_m
    fitted = least_squares(boundary_residual, initial, loss='soft_l1', f_scale=.001,
        bounds=(initial - [bound_center, bound_center, np.radians(15)],
                initial + [bound_center, bound_center, np.radians(15)]),
        ftol=1e-11, xtol=1e-11, gtol=1e-11)
    square_residual = boundary_residual(fitted.x)
    boundary_rms = float(np.sqrt(np.mean(square_residual ** 2)))
    if not fitted.success or boundary_rms > .0025:
        raise ValueError('Nominal-square boundary fit not supported within 2.5mm')
    face_center = plane['origin'] + fitted.x[:2] @ plane['axes']
    center = np.array(cube_center_from_face(face_center, plane['normal'], edge_m))
    rotation = np.array([[np.cos(fitted.x[2]), -np.sin(fitted.x[2])],
                         [np.sin(fitted.x[2]), np.cos(fitted.x[2])]])
    corners_uv = np.array([[-1, -1], [1, -1], [1, 1], [-1, 1]]) * edge_m / 2.
    corners = plane['origin'] + (corners_uv @ rotation.T + fitted.x[:2]) @ plane['axes']
    return {'method': 'measured dominant plane + nominal square hull fit + inward half-edge normal',
        'nominal_edge_m': edge_m, 'edge_is_not_confirmed_caliper_measurement': True,
        'face_center_depth_m': face_center.tolist(), 'cube_center_depth_m': center.tolist(),
        'outward_normal_depth': plane['normal'].tolist(), 'face_corners_depth_m': corners.tolist(),
        'plane_origin_depth_m': plane['origin'].tolist(),
        'measured_rectangle_center_depth_m': (plane['origin'] + np.array(rect[0]) @ plane['axes']).tolist(),
        'measured_face_sides_m': sorted(measured_sides.tolist()),
        'plane_inliers': int(plane['inliers'].sum()), 'plane_inlier_fraction': float(np.mean(plane['inliers'])),
        'plane_threshold_m': threshold_m, 'plane_rms_m': plane['rms_m'], 'plane_p95_m': plane['p95_m'],
        'square_boundary_rms_m': boundary_rms, 'face_hull_fill_ratio': float(fill),
        'absolute_center_verified': False,
        'assumptions': ['Selected dominant plane is one full physical cube face.',
            'Nominal edge is approximate; depth registration and boundary selection can be systematically biased.',
            'A high-support candidate is not an approved calibration pair.']}
