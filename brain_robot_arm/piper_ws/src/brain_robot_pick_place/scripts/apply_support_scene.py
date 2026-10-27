#!/usr/bin/env python3
"""Install explicit static support BOXes and verify MoveIt's actual world.

No motion, enable, joint, camera, Gazebo, collision-exemption or REMOVE API.
Validation imports no ROS. A candidate is never an implicitly accepted scene.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import time


def vector(value, size):
    if (not isinstance(value, list) or len(value) != size or
            any(type(v) not in (int, float) or not math.isfinite(v) for v in value)):
        raise ValueError('Expected a finite numeric vector')
    return [float(v) for v in value]


def geometry(spec):
    """Shape validation also usable for explicitly isolated, nondeployable tests."""
    if (not isinstance(spec, dict) or spec.get('schema') != 'piper_support_scene_v1' or
            spec.get('frame_id') != 'base_link' or
            not isinstance(spec.get('provenance'), str) or not spec['provenance'].strip()):
        raise ValueError('Explicit support geometry and provenance in base_link required')
    rows = spec.get('objects')
    if not isinstance(rows, list) or not 1 <= len(rows) <= 16:
        raise ValueError('One to sixteen explicit support objects required')
    boxes, names = [], set()
    for row in rows:
        if not isinstance(row, dict):
            raise ValueError('Support object must be a mapping')
        name = row.get('id')
        if not isinstance(name, str) or not re.fullmatch(r'piper_support_[A-Za-z0-9_]{1,64}', name) or name in names:
            raise ValueError('Unique namespaced support id required')
        center = vector(row.get('center_m'), 3)
        dimensions = vector(row.get('dimensions_m'), 3)
        rotation = vector(row.get('quaternion_xyzw'), 4)
        if (any(abs(v) > 10 for v in center) or any(not 0 < v <= 10 for v in dimensions) or
                abs(sum(v*v for v in rotation) - 1.) > 1e-8):
            raise ValueError('Finite solid BOX dimensions and unit quaternion required')
        names.add(name)
        boxes.append({'id': name, 'center_m': center, 'dimensions_m': dimensions,
                      'quaternion_xyzw': rotation})
    return boxes


def load_scene(path, expected_sha256):
    raw = Path(path).read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    if not re.fullmatch(r'[a-f0-9]{64}', expected_sha256) or digest != expected_sha256:
        raise ValueError('Support scene changed since startup validation')
    spec = json.loads(raw)
    if not isinstance(spec, dict) or spec.get('deployment_permitted') is not True:
        raise ValueError('Support geometry has not been accepted for deployment')
    return geometry(spec), digest


def collision_objects(boxes):
    from geometry_msgs.msg import Pose
    from moveit_msgs.msg import CollisionObject
    from shape_msgs.msg import SolidPrimitive
    result = []
    for box in boxes:
        item = CollisionObject()
        item.header.frame_id, item.id = 'base_link', box['id']
        item.operation = CollisionObject.ADD
        item.pose.orientation.w = 1.
        item.primitives = [SolidPrimitive(type=SolidPrimitive.BOX, dimensions=box['dimensions_m'])]
        pose = Pose()
        pose.position.x, pose.position.y, pose.position.z = box['center_m']
        pose.orientation.x, pose.orientation.y, pose.orientation.z, pose.orientation.w = box['quaternion_xyzw']
        item.primitive_poses = [pose]
        result.append(item)
    return result


def pose_values(pose):
    position = [pose.position.x, pose.position.y, pose.position.z]
    quaternion = [pose.orientation.x, pose.orientation.y, pose.orientation.z, pose.orientation.w]
    if not all(math.isfinite(v) for v in position + quaternion):
        raise ValueError('Nonfinite scene pose')
    norm = sum(v*v for v in quaternion)
    if norm == 0. and position == [0., 0., 0.]:
        quaternion = [0., 0., 0., 1.]
    elif abs(norm - 1.) > 1e-6:
        raise ValueError('Nonrigid scene pose')
    return position, quaternion


def compose(left, right):
    t, (x, y, z, w) = left
    v, (a, b, c, d) = right
    cross = [y*v[2]-z*v[1], z*v[0]-x*v[2], x*v[1]-y*v[0]]
    cross2 = [y*cross[2]-z*cross[1], z*cross[0]-x*cross[2], x*cross[1]-y*cross[0]]
    position = [t[i]+v[i]+2*w*cross[i]+2*cross2[i] for i in range(3)]
    quaternion = [w*a+x*d+y*c-z*b, w*b-x*c+y*d+z*a,
                  w*c+x*b-y*a+z*d, w*d-x*a-y*b-z*c]
    return position, quaternion


def same_box(actual, expected, frame_from_base=None, tolerance=1e-7):
    """Check actual geometry, not just object ids or ApplyPlanningScene.success."""
    if (actual.id != expected.id or expected.header.frame_id != 'base_link' or
            len(actual.primitives) != 1 or len(actual.primitive_poses) != 1 or
            actual.primitives[0].type != expected.primitives[0].type or
            actual.meshes or actual.planes or actual.mesh_poses or actual.plane_poses or
            actual.subframe_names or actual.subframe_poses):
        return False
    try:
        ap, aq = compose(pose_values(actual.pose), pose_values(actual.primitive_poses[0]))
        bp, bq = compose(pose_values(expected.pose), pose_values(expected.primitive_poses[0]))
        if actual.header.frame_id != 'base_link':
            if frame_from_base is None or frame_from_base.header.frame_id != actual.header.frame_id:
                return False
            bp, bq = compose(pose_values(frame_from_base.pose), (bp, bq))
    except ValueError:
        return False
    av, bv = ap + list(actual.primitives[0].dimensions), bp + list(expected.primitives[0].dimensions)
    return (len(av) == len(bv) and all(math.isfinite(v) for v in av + aq) and
            all(abs(x-y) <= tolerance for x, y in zip(av, bv)) and
            any(all(abs(x-sign*y) <= tolerance for x, y in zip(aq, bq)) for sign in (1., -1.)))


def bounded_scene_call(client, request, wait, remaining, readonly=False):
    """Retry reads once within the SAME deadline; never retry ambiguous Apply."""
    attempts = 2 if readonly else 1
    for attempt in range(attempts):
        left = remaining()
        if not math.isfinite(left) or left <= 0:
            raise TimeoutError('Support scene handshake deadline exceeded')
        future = client.call_async(request)
        wait(future, left / (attempts - attempt))
        if future.done() and future.result() is not None:
            return future.result()
        client.remove_pending_request(future)
        future.cancel()
    raise TimeoutError('Support scene service did not complete')


APPLY_CONFIRMED_BY_READBACK = object()  # Evidence of actual world, not a fabricated Apply ACK.


def waiting_scene_call(client, request, wait, alive, timeout_s, stage, readonly=False,
                       reconcile=None, emit=lambda **_: None, sleep=time.sleep):
    """Bound each wait, not the task. Retry reads; never resend an unknown write."""
    future = None
    attempt = 0
    started = time.monotonic()
    def event(status):
        emit(stage=stage, service=client.srv_name, status=status, attempt=attempt,
             elapsed_s=round(time.monotonic()-started, 3))
    try:
        while alive():
            if future is None:
                attempt += 1
                if not client.wait_for_service(timeout_sec=min(timeout_s, 1.)):
                    event('WAIT_SERVICE')
                    sleep(min(2., .25*min(attempt, 8)))
                    continue
                event('REQUEST')
                future = client.call_async(request)
            wait(future, timeout_s)
            if not alive():
                break
            if future.done():
                response = future.result()
                if response is None:
                    raise RuntimeError(stage + ': completed request has no response')
                event('RESPONSE')
                return response
            event('READ_TIMEOUT_RETRY' if readonly else 'APPLY_ACK_UNKNOWN_READBACK')
            if readonly:
                client.remove_pending_request(future)
                future.cancel()
                future = None
            elif reconcile is not None and reconcile():
                # An explicit negative ACK arriving during readback still wins.
                if future.done() and not future.result().success:
                    raise RuntimeError('MoveIt rejected static support scene')
                event('APPLY_CONFIRMED_BY_FULL_READBACK')
                return APPLY_CONFIRMED_BY_READBACK
            sleep(min(2., .25*min(attempt, 8)))
        raise InterruptedError(stage + ': context stopped; scene not accepted')
    finally:
        if future is not None and not future.done():
            # Only remove local response tracking. This is NOT rollback or
            # cancellation of a write already received by the server.
            client.remove_pending_request(future)
            future.cancel()


def install_and_verify(boxes, timeout_s=8., wait_until_ready=False):
    """Keep one scene baseline; only actual verified geometry authorizes return."""
    import rclpy
    from rclpy.context import Context
    from rclpy.executors import SingleThreadedExecutor
    from moveit_msgs.msg import PlanningSceneComponents
    from moveit_msgs.srv import ApplyPlanningScene, GetPlanningScene, GetPositionFK
    if not math.isfinite(timeout_s) or not 0 < timeout_s <= 30:
        raise ValueError('Finite bounded service timeout required')
    expected = collision_objects(boxes)
    deadline = time.monotonic() + timeout_s
    context = Context()
    rclpy.init(args=[], context=context)
    node = rclpy.create_node('install_static_support_scene', context=context)
    executor = SingleThreadedExecutor(context=context)
    apply_client = node.create_client(ApplyPlanningScene, '/apply_planning_scene')
    get_client = node.create_client(GetPlanningScene, '/get_planning_scene')
    fk_client = node.create_client(GetPositionFK, '/compute_fk')
    transaction_started = time.monotonic()

    def emit(**fields):
        print('SUPPORT_SCENE_STEP ' + json.dumps(fields, sort_keys=True), flush=True)

    def alive():
        return rclpy.ok(context=context)

    def remaining():
        left = deadline - time.monotonic()
        if left <= 0:
            raise TimeoutError('Support scene handshake deadline exceeded')
        return left

    def call(client, request, readonly=False, stage='', reconcile=None):
        wait = lambda future, seconds: rclpy.spin_until_future_complete(
            node, future, executor=executor, timeout_sec=seconds)
        if wait_until_ready:
            return waiting_scene_call(client, request, wait, alive, timeout_s, stage,
                                      readonly, reconcile, emit)
        return bounded_scene_call(client, request,
                                  wait, remaining, readonly)

    def read_scene(stage):
        request = GetPlanningScene.Request()
        request.components.components = (PlanningSceneComponents.WORLD_OBJECT_GEOMETRY |
                                         PlanningSceneComponents.ALLOWED_COLLISION_MATRIX |
                                         PlanningSceneComponents.ROBOT_STATE)
        return call(get_client, request, readonly=True, stage=stage).scene

    def matches(actual, expected, state, cache, stage='FK'):
        frame = actual.header.frame_id
        if frame != 'base_link' and frame not in cache:
            request = GetPositionFK.Request()
            request.header.frame_id = frame
            request.fk_link_names = ['base_link']
            request.robot_state = state
            response = call(fk_client, request, readonly=True, stage=stage)
            if (response.error_code.val != 1 or list(response.fk_link_names) != ['base_link'] or
                    len(response.pose_stamped) != 1 or response.pose_stamped[0].header.frame_id != frame):
                raise RuntimeError('Cannot verify base_link in the planning world frame')
            cache[frame] = response.pose_stamped[0]
        return same_box(actual, expected, cache.get(frame))

    try:
        if not wait_until_ready:
            for client in (apply_client, get_client, fk_client):
                if not client.wait_for_service(timeout_sec=remaining()):
                    raise TimeoutError('Support scene service unavailable')
        before = read_scene('GET_BEFORE')
        old = {item.id: item for item in before.world.collision_objects}
        before_frames = {}
        for item in expected:
            if item.id in old and not matches(old[item.id], item, before.robot_state, before_frames, 'FK_BEFORE'):
                raise RuntimeError('Conflicting existing support object: ' + item.id)
        def verify_snapshot(after, allow_missing=False):
            actual = {item.id: item for item in after.world.collision_objects}
            after_frames = {}
            if before.allowed_collision_matrix != after.allowed_collision_matrix:
                raise RuntimeError('Collision exemptions changed during support installation')
            if any(name not in actual or item != actual[name] for name, item in old.items()):
                raise RuntimeError('Existing world geometry changed during support installation')
            for item in expected:
                if item.id not in actual:
                    if allow_missing:
                        continue
                    raise RuntimeError('Support world geometry readback does not match')
                if not matches(actual[item.id], item, after.robot_state, after_frames, 'FK_AFTER'):
                    raise RuntimeError('Support world geometry readback does not match')
            return all(item.id in actual for item in expected), after_frames

        def reconcile_apply():
            complete, _ = verify_snapshot(read_scene('GET_RECONCILE_APPLY'), allow_missing=True)
            return complete

        missing = [item for item in expected if item.id not in old]
        apply_readback = False
        if missing:
            request = ApplyPlanningScene.Request()
            request.scene.is_diff = True
            request.scene.robot_state.is_diff = True
            request.scene.world.collision_objects = missing
            response = call(apply_client, request, stage='APPLY_ADD_MISSING', reconcile=reconcile_apply)
            apply_readback = response is APPLY_CONFIRMED_BY_READBACK
            if not apply_readback and not response.success:
                raise RuntimeError('MoveIt rejected static support scene')
        after = read_scene('GET_AFTER')
        _, after_frames = verify_snapshot(after)
        return {'verified_object_ids': [item.id for item in expected],
                'added_object_ids': [item.id for item in missing],
                'geometry_readback_matches': True, 'allowed_collision_matrix_unchanged': True,
                'planning_frames_verified_by_model_fk': sorted(after_frames),
                'existing_world_objects_unchanged': True,
                'apply_confirmed_by_readback_without_ack': apply_readback,
                'wait_until_ready': wait_until_ready,
                'handshake_elapsed_s': time.monotonic()-transaction_started}
    finally:
        # No rollback/removal: an investigation failure must not erase a real obstacle.
        executor.shutdown()
        node.destroy_node()
        if rclpy.ok(context=context):
            rclpy.shutdown(context=context)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['validate', 'apply'])
    parser.add_argument('--scene', required=True)
    parser.add_argument('--expected-sha256', required=True)
    parser.add_argument('--timeout', type=float, default=8.)
    parser.add_argument('--wait-for-services', action='store_true',
                        help='Keep task, retry reads; timeout bounds each wait, not the transaction')
    parser.add_argument('--report')
    args = parser.parse_args(argv)
    result = {'success': False, 'action': args.action, 'motion_commands': 0}
    try:
        boxes, digest = load_scene(args.scene, args.expected_sha256)
        result.update(scene_sha256=digest, object_ids=[box['id'] for box in boxes])
        if args.action == 'apply':
            result.update(install_and_verify(boxes, args.timeout, args.wait_for_services))
        result['success'] = True
    except Exception as error:
        result['error'] = str(error)
    if args.report:
        with Path(args.report).open('x', encoding='utf-8') as stream:
            json.dump(result, stream, indent=2)
            stream.write('\n')
    print(json.dumps(result))
    return 0 if result['success'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
