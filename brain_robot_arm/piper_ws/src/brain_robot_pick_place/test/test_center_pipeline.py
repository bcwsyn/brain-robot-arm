"""Offline AUTO1 centre transport, no ROS init or device/client operations."""
from copy import deepcopy
import os
from pathlib import Path
import subprocess
import sys

import numpy as np
import pytest
from std_msgs.msg import Header
from diagnostic_msgs.msg import DiagnosticArray, DiagnosticStatus, KeyValue
from sensor_msgs_py import point_cloud2

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from cube_center_node import center_observation, ExactPairBuffer, stamp_ns
from cube_center_geometry import square_hypothesis


def inputs():
    header = Header()
    header.frame_id = 'camera_depth_optical_frame'
    header.stamp.sec, header.stamp.nanosec = 101, 123456789
    center = np.array([.005, -.002, .1348])
    axis = np.linspace(-.0145, .0145, 31)
    x, y = np.meshgrid(axis, axis)
    points = np.c_[x.ravel(), y.ravel(), np.zeros(x.size)] + center - [0, 0, .0145]
    cloud = point_cloud2.create_cloud_xyz32(deepcopy(header), points)
    values = {'qualified': 1, 'x': .005, 'y': -.002, 'z': .1203,
              'depth_stamp_sec': 101, 'depth_stamp_nanosec': 123456789,
              'color_center_covered': 1, 'size_x': .029, 'size_y': .029, 'size_z': .1203,
              'samples': len(points), 'coverage': .9, 'span': .9, 'mad_m': 0,
              'capture_reference_u': .5375, 'capture_reference_v': .825,
              'capture_reference_covered': 1}
    observation = DiagnosticArray(header=header, status=[DiagnosticStatus(
        name='purple_cube_rgbd_observation/v2', level=bytes([0]),
        values=[KeyValue(key=k, value=str(v)) for k, v in values.items()])])
    return observation, cloud, center, points


def set_field(observation, name, value):
    for field in observation.status[0].values:
        if field.key == name:
            field.value = str(value)
            return
    raise KeyError(name)


def test_node_uses_identical_shared_face_algorithm_not_surface_ray():
    observation, cloud, known, points = inputs()
    old = deepcopy(observation)
    output = center_observation(observation, cloud, .029)
    values = {p.key: float(p.value) for p in output.status[0].values}
    result = [values['center_'+a] for a in 'xyz']
    assert result == pytest.approx(known, abs=1e-7)
    assert result == pytest.approx(square_hypothesis(points, .029)['cube_center_depth_m'], abs=1e-7)
    assert output.header == observation.header == cloud.header
    assert output.status[0].name == 'purple_cube_geometric_center/v1'
    assert values['absolute_center_verified'] == 0
    assert values['z'] == .1203  # Identity surface is NOT relabelled as the centre.
    assert observation == old
    corners = [[values[f'corner_{i}_{a}'] for a in 'xyz'] for i in range(8)]
    assert np.mean(corners, axis=0) == pytest.approx(result, abs=1e-12)


@pytest.mark.parametrize('field,value', [
    ('coverage', .1), ('qualified', 0), ('samples', 99),
    ('depth_stamp_sec', 0), ('depth_stamp_nanosec', 999999999), ('x', float('nan'))])
def test_bad_or_unpaired_measurement_has_no_center(field, value):
    observation, cloud, _, _ = inputs()
    set_field(observation, field, value)
    with pytest.raises(ValueError):
        center_observation(observation, cloud, .029)


def test_adjacent_stamp_wrong_frame_duplicate_field_and_partial_face_rejected():
    observation, cloud, _, points = inputs()
    cloud.header.stamp.nanosec += 1
    with pytest.raises(ValueError):
        center_observation(observation, cloud, .029)
    observation, cloud, _, _ = inputs()
    cloud.header.frame_id = 'camera_color_optical_frame'
    with pytest.raises(ValueError):
        center_observation(observation, cloud, .029)
    observation, cloud, _, _ = inputs()
    observation.status[0].values.append(KeyValue(key='x', value='0'))
    with pytest.raises(ValueError):
        center_observation(observation, cloud, .029)
    observation, cloud, _, _ = inputs()
    partial = points[points[:, 0] > .005]
    set_field(observation, 'samples', len(partial))
    cloud = point_cloud2.create_cloud_xyz32(observation.header, partial)
    with pytest.raises(ValueError, match='complete nominal square'):
        center_observation(observation, cloud, .029)


@pytest.mark.parametrize('cloud_first', [False, True])
def test_exact_join_both_orders_preserves_original_stamps(cloud_first):
    observation, cloud, _, _ = inputs()
    buffer = ExactPairBuffer()
    first, second = (cloud, observation) if cloud_first else (observation, cloud)
    assert buffer.put(first, cloud_first, 1.) is None
    pair = buffer.put(second, not cloud_first, 1.1)
    assert pair == (observation, cloud, 1.)
    assert buffer.put(first, cloud_first, 1.2) is None  # No double-count/replay.


def test_exact_join_never_uses_adjacent_frame_and_remains_bounded():
    observation, cloud, _, _ = inputs()
    buffer = ExactPairBuffer(capacity=2)
    assert buffer.put(observation, False, 1.) is None
    cloud.header.stamp.nanosec += 1
    assert buffer.put(cloud, True, 1.1) is None
    for _ in range(20):
        other = deepcopy(cloud)
        other.header.stamp.nanosec += 1 + _
        assert buffer.put(other, True, 1.2) is None
    assert len(buffer.clouds) == 2
    assert stamp_ns(observation.header) != stamp_ns(cloud.header)


def test_python_face_to_cpp_decode_plan_capture_and_missing_field_rejection(tmp_path):
    executable = os.environ.get('AUTO1_CENTER_REPLAY_BIN')
    if not executable:
        pytest.skip('Isolated C++ replay binary not supplied')
    observation, cloud, known, _ = inputs()
    output = center_observation(observation, cloud, .029)
    fixture = tmp_path / 'center_snapshot.tsv'
    # Generated fixture, not repository source or calibration evidence.
    fixture.write_text(f'{output.header.stamp.sec} {output.header.stamp.nanosec} '
                       f'{output.header.frame_id}\n' +
                       ''.join(f'{v.key} {v.value}\n' for v in output.status[0].values))
    result = subprocess.run([executable, str(fixture)], capture_output=True, text=True, timeout=10)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'EXACT_CENTER_PLAN_CAPTURE_PASS' in result.stdout
    assert 'NO_SURFACE_FALLBACK_PASS' in result.stdout
