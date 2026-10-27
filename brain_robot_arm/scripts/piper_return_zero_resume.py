#!/usr/bin/env python3
"""Same-session return-only authority, passive checks and original reset request.

No joint/gripper/enable/mode command publisher. The reset action calls the
existing controller once AFTER fresh state and complete original-path checks.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import socket
import stat
import struct
import tempfile
import time
import xml.etree.ElementTree as ET

RELEASE_SEQUENCE = ('CLOSING_GRIPPER', 'LIFTING', 'HOLDING', 'RELEASE_LOWERING',
                    'RELEASING', 'RELEASED', 'RELEASE_RETREATING',
                    'RELEASE_COMPLETE_HOLDING_SAFE_RETREAT')
RECORDS = {'RETURN\tRELEASE_RETREAT_CONFIRMED', 'RETURN\tRESUMING_ZERO_ONLY',
           'RETURN\tZERO_RETURN_ACTIVE', 'RETURN\tZERO_REACHED',
           'RETURN\tDISABLE_STARTED'}
ZERO = [0.] * 6


def digest(raw):
    return hashlib.sha256(raw).hexdigest()


def private_json(path):
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    with os.fdopen(fd) as stream:
        info = os.fstat(stream.fileno())
        if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid() or
                info.st_nlink != 1 or info.st_mode & 0o077 or not 0 < info.st_size < 65536):
            raise ValueError('RETURN_INTENT_NOT_PRIVATE_REGULAR_FILE')
        return json.load(stream)


def publish_private(path, value):
    path = Path(path)
    fd, temporary = tempfile.mkstemp(prefix='.return_intent_', dir=path.parent)
    try:
        with os.fdopen(fd, 'w') as out:
            json.dump(value, out, sort_keys=True, allow_nan=False)
            out.flush(); os.fsync(out.fileno())
        os.link(temporary, path)  # Immutable: a later attempt cannot renew it.
    finally:
        os.unlink(temporary)


def append_record(log_dir, record):
    if record not in RECORDS:
        raise ValueError('UNKNOWN_RETURN_RECORD')
    with (Path(log_dir)/'runtime_recovery.journal').open('a') as out:
        out.write(record+'\n'); out.flush(); os.fsync(out.fileno())


def released(states):
    # All post-close transitions must be ordered, not merely found anywhere.
    tail = states[states.index(RELEASE_SEQUENCE[0]):] if RELEASE_SEQUENCE[0] in states else []
    compact = [s for i, s in enumerate(tail) if i == 0 or s != tail[i-1]]
    return compact == list(RELEASE_SEQUENCE)


def validate_intent(path, session, scene_sha):
    path = Path(path)
    value = private_json(path)
    if (path.parent.name != session or value.get('schema') != 'PIPER_RETURN_ZERO_V1' or
            value.get('session') != session or value.get('scene_sha256') != scene_sha or
            value.get('target_rad') != ZERO):
        raise ValueError('RETURN_SESSION_SCENE_OR_ORIGINAL_GOAL_MISMATCH')
    for filename, expected in value['files'].items():
        if digest(Path(filename).read_bytes()) != expected:
            raise ValueError('RETURN_CONFIG_CHANGED:'+filename)
    journal = Path(value['release_log'])/'runtime_recovery.journal'
    all_rows = journal.read_bytes()
    if any(row in all_rows.decode().splitlines() for row in (
            'USER_SIGNAL', 'EXTERNAL_STOP', 'RETURN\tZERO_REACHED', 'RETURN\tDISABLE_STARTED')):
        raise ValueError('ORIGINAL_SESSION_CANCELLED_OR_RETURN_FINISHED')
    raw = all_rows[:value['release_prefix_bytes']]
    if digest(raw) != value['release_prefix_sha256'] or not raw.endswith(b'\n'):
        raise ValueError('RETURN_RELEASE_EVIDENCE_CHANGED')
    rows = raw.decode().splitlines()
    if (not released([r[6:] for r in rows if r.startswith('STATE\t')]) or
            any(not r.startswith('STATE\t') for r in rows)):
        raise ValueError('RETURN_RELEASE_RETREAT_NOT_COMPLETE')
    return value


def return_eligible(log_dir, path, session, scene_sha):
    try:
        intent = validate_intent(path, session, scene_sha)
        rows = (Path(log_dir)/'runtime_recovery.journal').read_text().splitlines()
        initial = str(Path(log_dir).resolve()) == intent['release_log']
        marker = 'RETURN\tRELEASE_RETREAT_CONFIRMED' if initial else 'RETURN\tRESUMING_ZERO_ONLY'
        if marker not in rows or 'RETURN\tZERO_RETURN_ACTIVE' not in rows:
            raise ValueError('RETURN_NOT_ACTIVE')
        if any(r in rows for r in ('RETURN\tDISABLE_STARTED', 'RETURN\tZERO_REACHED')):
            raise ValueError('RETURN_ALREADY_REACHED_OR_DISABLE_STARTED')
        start = rows.index(marker)
        if rows.index('RETURN\tZERO_RETURN_ACTIVE') != start+1:
            raise ValueError('RETURN_STAGE_ORDER_INVALID')
        if not initial and start != 0:
            raise ValueError('RETURN_RESUME_ATTEMPT_NOT_RETURN_ONLY')
        if initial:
            prefix = rows[:start]
            if not released([r[6:] for r in prefix if r.startswith('STATE\t')]):
                raise ValueError('RETURN_RELEASE_HISTORY_INVALID')
        allowed = {'STATE\tWAITING_FOR_LEVEL_ALIGN', 'STATE\tFAULT_ESTOP',
                   'CAN_FAULT_STOP', 'SOFTWARE_STOP'}
        if any(r not in allowed for r in rows[start+2:]):
            raise ValueError('RETURN_UNEXPECTED_POST_RELEASE_STATE')
        return True, 'CAN_INTERRUPTION_DURING_CONFIRMED_EMPTY_RETURN'
    except (OSError, ValueError, KeyError, TypeError) as error:
        return False, str(error)


def joint_path(origin, target=ZERO, max_step=.002):
    if (len(origin) != 6 or len(target) != 6 or
            not all(math.isfinite(v) for v in list(origin)+list(target)) or target != ZERO):
        raise ValueError('INVALID_OR_NONORIGINAL_RETURN_GOAL')
    count = max(1, math.ceil(max(abs(a-b) for a, b in zip(origin, target))/max_step))
    return [[a+(b-a)*i/count for a, b in zip(origin, target)] for i in range(count+1)]


class PassiveCan:
    """RX only; kernel timestamps prevent queued old status becoming fresh."""
    def __init__(self, interface):
        self.sock = socket.socket(socket.PF_CAN, socket.SOCK_RAW, socket.CAN_RAW)
        self.sock.setsockopt(socket.SOL_SOCKET, 35, 1)  # SO_TIMESTAMPNS on this Linux.
        self.sock.bind((interface,)); self.sock.setblocking(False)
        self.status = {}; self.gripper = None; self.fault = None

    def accept(self, ident, data, stamp, epoch):
        if not 0 <= epoch-stamp <= .25:
            return
        if 0x261 <= ident <= 0x266 and len(data) == 8:
            self.status[ident] = (stamp, data[5])
            if data[5] != 0x40:
                self.fault = 'AXIS_DISABLED_OR_FAULT_NO_AUTOMATIC_REENABLE'
        if ident in (0x2A8, 0x3A7) and len(data) == 8:
            opening = int.from_bytes(data[:4], 'big', signed=True)/1e6
            self.gripper = (stamp, opening, data[6])
            if data[6] != 0x40:
                self.fault = 'GRIPPER_DISABLED_OR_FAULT'

    def pump(self):
        for _ in range(8192):
            try:
                frame, ancillary, flags, _ = self.sock.recvmsg(16, socket.CMSG_SPACE(16))
            except BlockingIOError:
                break
            if len(frame) != 16 or flags & (socket.MSG_TRUNC | socket.MSG_CTRUNC):
                continue
            stamps = [struct.unpack('qq', data[:16]) for level, kind, data in ancillary
                      if level == socket.SOL_SOCKET and kind == 35 and len(data) >= 16]
            ident, size, data = struct.unpack('=IB3x8s', frame)
            if len(stamps) == 1 and not ident & 0xE0000000:
                sec, ns = stamps[0]
                self.accept(ident, data[:size], sec+ns*1e-9, time.time())

    def ready(self, epoch, opening):
        return (not self.fault and len(self.status) == 6 and
                all(0 <= epoch-t <= .25 and value == 0x40 for t, value in self.status.values()) and
                self.gripper is not None and 0 <= epoch-self.gripper[0] <= .25 and
                abs(self.gripper[1]-opening) <= .003 and 0 <= self.gripper[1] <= .1003 and
                self.gripper[2] == 0x40)


class ReturnReview:
    def __init__(self, args):
        import rclpy
        from rclpy.qos import QoSProfile, ReliabilityPolicy
        from sensor_msgs.msg import JointState
        from piper_msgs.msg import PiperStatusMsg
        from piper_runtime_can_resume import StableFeedback
        self.ros = rclpy; self.args = args
        self.node = rclpy.create_node('return_zero_review_'+str(os.getpid()))
        self.feedback = StableFeedback(); self.raw = None
        self.deadline = time.monotonic()+60.
        self.subs = [self.node.create_subscription(JointState, '/joint_states',
            lambda m: self.feedback.joints(m, time.monotonic()),
            QoSProfile(depth=1, reliability=ReliabilityPolicy.BEST_EFFORT)),
            self.node.create_subscription(PiperStatusMsg, '/arm_status',
            lambda m: self.feedback.status(m, time.monotonic()), 1)]

    def alive(self):
        veto = Path(self.args.veto)
        if not self.ros.ok() or veto.exists() or veto.is_symlink():
            raise RuntimeError('EXTERNAL_OR_OPERATOR_STOP')
        if time.monotonic() > self.deadline:
            raise RuntimeError('RETURN_REVIEW_WAIT_EXHAUSTED_NO_MOTION')
        if self.feedback.fault or (self.raw is not None and self.raw.fault):
            raise RuntimeError(self.feedback.fault or self.raw.fault)

    def spin(self):
        self.alive()
        if self.raw is not None: self.raw.pump()
        self.ros.spin_once(self.node, timeout_sec=.001)
        self.alive()

    def call(self, cls, name, request, before_send=None):
        client = self.node.create_client(cls, name)
        try:
            while not client.service_is_ready(): self.spin()
            self.alive()
            if before_send is not None: before_send()
            future = client.call_async(request)
            end = time.monotonic()+10.
            while not future.done():
                self.spin()
                if time.monotonic() >= end: raise RuntimeError('RETURN_SERVICE_TIMEOUT:'+name)
            self.alive()
            if future.result() is None: raise RuntimeError('MISSING_TYPED_RESPONSE:'+name)
            return future.result()
        finally:
            self.node.destroy_client(client)

    def parameters(self, node, names):
        from rcl_interfaces.srv import GetParameters
        return self.call(GetParameters, node+'/get_parameters', GetParameters.Request(names=names)).values

    def snapshot(self):
        from moveit_msgs.msg import PlanningSceneComponents as C
        from moveit_msgs.srv import GetPlanningScene
        from rosidl_runtime_py.convert import message_to_ordereddict
        request = GetPlanningScene.Request()
        request.components.components = C.WORLD_OBJECT_GEOMETRY | C.ALLOWED_COLLISION_MATRIX | C.OCTOMAP | C.ROBOT_STATE_ATTACHED_OBJECTS
        scene = self.call(GetPlanningScene, '/get_planning_scene', request).scene
        if scene.robot_state.attached_collision_objects:
            raise ValueError('ATTACHED_OBJECT_PRESENT_AFTER_RELEASE')
        objects = sorted(scene.world.collision_objects, key=lambda o: o.id)
        world = [message_to_ordereddict(o) for o in objects]
        for o in world: o['header']['stamp'] = {'sec': 0, 'nanosec': 0}
        octomap = message_to_ordereddict(scene.world.octomap)
        octomap['header']['stamp'] = {'sec': 0, 'nanosec': 0}
        payload = [world, message_to_ordereddict(scene.allowed_collision_matrix), octomap]
        return digest(json.dumps(payload, sort_keys=True).encode())

    def settings(self):
        values = self.parameters('/visual_search_controller', ['reset_joint_positions'])
        target = list(values[0].double_array_value)
        if values[0].type != 8 or target != ZERO:
            raise ValueError('ORIGINAL_ZERO_GOAL_CHANGED')
        values = self.parameters('/grasp_lift_executor', ['gripper_open_value'])
        # Current original executor uses an integer CAN-unit opening target.
        if values[0].type != 2 or values[0].integer_value != 99000:
            raise ValueError('ORIGINAL_OPEN_TARGET_CHANGED')
        return .099

    def ready(self, opening):
        self.spin()
        return self.feedback.ready(time.monotonic()) and self.raw.ready(time.time(), opening)

    def check_path(self, intent):
        from moveit_msgs.msg import RobotState
        from moveit_msgs.srv import GetStateValidity
        opening = self.settings()
        self.raw = PassiveCan('can0')
        try:
            while not self.ready(opening): pass
            origin = list(self.feedback.positions)
            urdf = self.parameters('/move_group', ['robot_description'])[0].string_value
            if digest(urdf.encode()) != intent['urdf_sha256'] or self.snapshot() != intent['world_sha256']:
                raise ValueError('RETURN_MODEL_OR_SCENE_CHANGED')
            limits = {j.attrib['name']: (float(j.find('limit').attrib['lower']), float(j.find('limit').attrib['upper']))
                      for j in ET.fromstring(urdf).findall('joint') if j.attrib['type'] in ('revolute', 'prismatic')}
            names = ['joint'+str(i) for i in range(1, 9)]
            path = joint_path(origin)
            for q in path:
                self.alive()
                if not self.ready(opening): raise ValueError('FEEDBACK_LOST_DURING_RETURN_REVIEW')
                values = q+[self.raw.gripper[1]/2, -self.raw.gripper[1]/2]
                if any(n not in limits or not limits[n][0]-1e-10 <= v <= limits[n][1]+1e-10
                       for n, v in zip(names, values)):
                    raise ValueError('RETURN_PATH_JOINT_LIMIT')
                state = RobotState(); state.joint_state.name = names; state.joint_state.position = values
                request = GetStateValidity.Request(group_name='arm', robot_state=state)
                if not self.call(GetStateValidity, '/check_state_validity', request).valid:
                    raise ValueError('RETURN_PATH_COLLISION')
            if self.snapshot() != intent['world_sha256'] or not self.ready(opening):
                raise ValueError('RETURN_SCENE_OR_FEEDBACK_CHANGED_AFTER_REVIEW')
            if max(abs(a-b) for a, b in zip(origin, self.feedback.positions)) > .001:
                raise ValueError('RETURN_START_MOVED_AFTER_REVIEW')
            self.settings(); self.alive()
            return {'sample_count': len(path), 'start_rad': origin, 'target_rad': ZERO,
                    'all_six_axes_already_enabled': True, 'opening_m': self.raw.gripper[1],
                    'same_world_and_model': True, 'max_joint_sample_step_rad': .002}
        except BaseException:
            self.raw.sock.close(); self.raw = None
            raise

    def confirm_start(self, origin):
        if (not self.ready(.099) or
                max(abs(a-b) for a, b in zip(origin, self.feedback.positions)) > .001):
            raise ValueError('RETURN_START_OR_FRESH_STATE_CHANGED_BEFORE_REQUEST')

    def close(self):
        if self.raw is not None: self.raw.sock.close()
        self.node.destroy_node()


def run(args):
    import rclpy
    from std_srvs.srv import Trigger
    rclpy.init(args=[])
    review = ReturnReview(args)
    report = {'success': False, 'action': args.action, 'joint_or_gripper_commands': 0, 'reset_requests': 0}
    try:
        if args.action == 'create':
            rows = (Path(args.log_dir)/'runtime_recovery.journal').read_bytes()
            if not rows.endswith(b'\n') or any(not r.startswith('STATE\t') for r in rows.decode().splitlines()):
                raise ValueError('ORIGINAL_RELEASE_JOURNAL_INVALID')
            if not released([r[6:] for r in rows.decode().splitlines()]):
                raise ValueError('ORIGINAL_RELEASE_RETREAT_NOT_CONFIRMED')
            review.settings()
            intent = {'schema': 'PIPER_RETURN_ZERO_V1', 'session': args.session,
                      'scene_sha256': args.scene_sha, 'target_rad': ZERO,
                      'release_log': str(Path(args.log_dir).resolve()), 'release_prefix_bytes': len(rows),
                      'release_prefix_sha256': digest(rows), 'created_epoch_s': time.time(),
                      'urdf_sha256': digest(review.parameters('/move_group', ['robot_description'])[0].string_value.encode()),
                      'world_sha256': review.snapshot(),
                      'files': {str(Path(p).resolve()): digest(Path(p).read_bytes()) for p in args.bind}}
            if Path(args.intent).parent.name != args.session: raise ValueError('WRONG_SESSION_DIRECTORY')
            publish_private(args.intent, intent)
            append_record(args.log_dir, 'RETURN\tRELEASE_RETREAT_CONFIRMED')
        else:
            intent = validate_intent(args.intent, args.session, args.scene_sha)
            from piper_runtime_can_resume import classify
            decision = classify(args.prior_log_dir, return_intent=args.intent,
                                session=args.session, scene_sha=args.scene_sha)
            if not decision['eligible'] or decision.get('resume_kind') != 'return_zero_only':
                raise ValueError('PRIOR_RETURN_AUTHORITY_REJECTED:'+decision['reason'])
            report.update(review.check_path(intent))
            if args.action == 'reset':
                # check_path has just matched current start, all enabled axes,
                # original scene and original goal. One request, never replay.
                review.alive()
                def authorize_request():
                    review.confirm_start(report['start_rad'])
                    report['reset_requests'] = 1
                response = review.call(Trigger, '/visual_search_controller/reset', Trigger.Request(),
                                       before_send=authorize_request)
                if not response.success: raise ValueError('ORIGINAL_RESET_REJECTED:'+response.message)
                report['actual_zero_confirmed'] = False  # ACK is not arrival.
        report['success'] = True
    except Exception as error:
        report['reason'] = str(error)
    finally:
        if args.report: publish_private(args.report, report)
        print(json.dumps(report, ensure_ascii=False), flush=True)
        review.close()
        if rclpy.ok(): rclpy.shutdown()
    return 0 if report['success'] else 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('create', 'verify', 'reset'))
    for name in ('log-dir', 'intent', 'session', 'scene-sha', 'veto'):
        parser.add_argument('--'+name, required=True)
    parser.add_argument('--prior-log-dir', default='')
    parser.add_argument('--bind', action='append', default=[])
    parser.add_argument('--report')
    return run(parser.parse_args())


if __name__ == '__main__':
    raise SystemExit(main())
