#!/usr/bin/env python3
"""Read-only recovery decisions and ROS verification. Never sends robot commands."""
import argparse
import json
import math
import os
from pathlib import Path
import re
import stat
import tempfile
import time


PRE_CLOSE_STATES = {
    'WAITING_FOR_LEVEL_ALIGN', 'OPENING_GRIPPER', 'PREPARED',
    # Actual AUTO1 stages. These are before close, not new retry authority
    # after contact; EVERY visited phase is still checked below.
    'WAITING_FOR_COARSE_TARGET_TF', 'AUTOMATIC_RGB_PREGRASP', 'AUTOMATIC_RGB_DESCENT',
    'FROZEN_MODEL_RESUME_CHECKING',
    'ALIGNED_PREGRASP_PLANNING', 'ALIGNED_PREGRASP_REACHED',
    'DEPTH_GUIDED_COARSE_APPROACH', 'TERMINAL_DEPTH_REMEASURE_HOLDING',
    'COARSE_ATTITUDE_SEARCH_HOLDING',
    'WAITING_FOR_MATCHED_RGB_TF',  # Before close only; history/checkpoint gates remain unchanged.
    'FROZEN_TRAVEL_REVIEW_HOLDING',  # Planning-only wait; same frozen pre-close contract.
    'TERMINAL_CENTER_ACQUISITION_HOLDING', 'TARGET_DIRECTED_PREGRASP_PLANNING',
    'TOP_DOWN_PREGRASP_PLANNING', 'TOP_DOWN_PREGRASP_REACHED',
    'TOP_DOWN_DESCENT_EXECUTING', 'GRASP_LANDING_SINGLE_CORRECTION', 'GRASP_READY',
    'AUTOMATIC_RGB_CAPTURE_CORRECTION', 'AUTOMATIC_RGB_APPROACH_CORRECTION',
}
RECOVERABLE_FAULTS = {
    'FAULT_FROZEN_RESUME_MODEL_OR_FEEDBACK_REJECTED',
    'FAULT_FROZEN_RESUME_CURRENT_RGB_TF_REJECTED',
    'FAULT_ESTOP', 'FAULT_TERMINAL_DEPTH_STAGE_FAILED',
    'FAULT_TARGET_DIRECTED_PREGRASP_EXECUTION_FAILED',
    'FAULT_TARGET_DIRECTED_DESCENT_EXECUTION_FAILED',
    'FAULT_TOP_DOWN_PREGRASP_EXECUTION_FAILED', 'FAULT_TOP_DOWN_DESCENT_FAILED',
    'FAULT_AUTOMATIC_RGB_STEP_EXECUTION_FAILED',
    'FAULT_AUTOMATIC_RGB_LOCKED_OBSERVATION_UNAVAILABLE',
}


FROZEN_PHASES = {'TARGET_DIRECTED_PREGRASP_PLANNING','AUTOMATIC_RGB_PREGRASP',
    'AUTOMATIC_RGB_DESCENT','AUTOMATIC_RGB_CAPTURE_CORRECTION','GRASP_READY',
    'FROZEN_MODEL_RESUME_CHECKING','FROZEN_TRAVEL_REVIEW_HOLDING'}


def private_checkpoint(path):
    try:
        p=Path(path)
        s=p.lstat()
        if not stat.S_ISREG(s.st_mode) or s.st_uid!=os.geteuid() or s.st_nlink!=1 or s.st_mode&0o077 or not 0<s.st_size<=32768:
            return None
        return str(p.resolve(strict=True))
    except (OSError,ValueError,TypeError):
        return None


def classify(log_dir, prior_checkpoint=None, return_intent='', session='', scene_sha=''):
    root = Path(log_dir)
    def read(name):
        path = root / name
        return path.read_text(errors='replace') if path.is_file() else ''
    journal = read('runtime_recovery.journal')
    rows = journal.splitlines()
    states = [row[6:] for row in rows if row.startswith('STATE\t')]
    report = {'eligible': False, 'stage': states[-1] if states else None,
              'old_trajectory_replay': False, 'frozen_target_restored': False}
    def reject(reason):
        return {**report, 'reason': reason}
    if not journal.endswith('\n') or not states:
        return reject('MISSING_OR_INCOMPLETE_STAGE_JOURNAL')
    if 'EXTERNAL_STOP' in rows or 'USER_SIGNAL' in rows:
        return reject('EXTERNAL_OR_OPERATOR_STOP')
    from piper_return_zero_resume import RECORDS, RELEASE_SEQUENCE, return_eligible
    if any(row not in {'SOFTWARE_STOP', 'CAN_FAULT_STOP'} | RECORDS and not row.startswith('STATE\t') for row in rows):
        return reject('UNKNOWN_JOURNAL_RECORD')
    returning = any(row.startswith('RETURN\t') for row in rows)
    # The original all-history pre-close restriction remains unchanged unless
    # the explicit same-session empty-return contract is present.
    permitted = PRE_CLOSE_STATES | RECOVERABLE_FAULTS | (set(RELEASE_SEQUENCE) if returning else set())
    if any(state not in permitted for state in states):
        return reject('CLOSE_OR_OTHER_NONRECOVERABLE_PHASE_VISITED')
    visual = read('visual_stack.log')
    health = read('can_health.log')
    if 'REQUIRED_CONTROL_PROCESS_EXITED' in health or re.search(
            r'process has died.*exit code -(?:6|11)\b', visual):
        return reject('CONTROL_PROCESS_CRASH')
    if 'CAN_STOP_NOT_ACKNOWLEDGED:' in health:
        return reject('STOP_DELIVERY_EXPLICITLY_NOT_ACKNOWLEDGED')
    guard_can = any(reason in health for reason in (
        'CAN_RX_STALLED_3S:', 'CAN_INTERFACE_LOST:', 'GS_USB_ECHO_ID_ERROR:'))
    driver = read('piper_driver.log')
    paired_tf_loss = (driver.rfind('can0 feedback lost;') > driver.rfind('feedback recovered after') and
        'NEAR_RGB_REJECTED:EXACT_IMAGE_TF_UNAVAILABLE' in visual and
        'SOFTWARE_STOP' in rows)
    if not (guard_can or paired_tf_loss):
        return reject('NO_CONFIRMED_CAN_INTERRUPTION')
    if not ('CAN_FAULT_STOP' in rows or 'SOFTWARE_STOP' in rows):
        return reject('STOP_NOT_ACKNOWLEDGED_BY_EXECUTOR')
    if returning:
        if 'CAN_STOP_ACKNOWLEDGED:' not in health:
            return reject('RETURN_STOP_ACK_MISSING')
        eligible, reason = return_eligible(root, return_intent, session, scene_sha)
        if not eligible:
            return reject(reason)
        return {**report, 'eligible': True, 'reason': reason,
                'resume_kind': 'return_zero_only', 'checkpoint': '',
                'return_intent': str(Path(return_intent).resolve()),
                'model_contents_validated': False}
    requires_frozen=bool(prior_checkpoint) or any(s in FROZEN_PHASES for s in states)
    checkpoint=private_checkpoint(root/'frozen_model.checkpoint')
    if not checkpoint and prior_checkpoint:
        checkpoint=private_checkpoint(prior_checkpoint)
    if requires_frozen and not checkpoint:
        return reject('FROZEN_CHECKPOINT_MISSING_OR_NOT_PRIVATE_NO_NEW_DEPTH_FALLBACK')
    # A CAN loss while the original observation trajectory is still in PREPARE
    # must not turn its partially reached pose into an observation-ready pose.
    # Replan that original goal from NEW feedback; never replay its old points.
    visual_states = re.findall(
        r'\[visual_search_controller\]: STATE -> ([A-Z_]+) \(([^)]+)\)', visual)
    original_prepare = [i for i, (state, reason) in enumerate(visual_states)
                        if state == 'PREPARE' and reason == 'START_AUTHORIZED']
    observation_incomplete = (not checkpoint and original_prepare and
        all(s in {'WAITING_FOR_LEVEL_ALIGN'} | RECOVERABLE_FAULTS for s in states) and
        all(s in {'PREPARE', 'FAULT', 'STOPPED'}
            for s, _ in visual_states[original_prepare[-1]:]))
    return {**report,'eligible':True,'reason':'CAN_INTERRUPTION_BEFORE_CLOSE',
        'resume_kind':('frozen_model' if checkpoint else
                       'observation_replan' if observation_incomplete else 'fresh_reacquire'),
        'checkpoint':checkpoint or '', 'model_contents_validated':False}


def write_resume_permit(path,session,checkpoint,veto):
    checkpoint=private_checkpoint(checkpoint)
    if not checkpoint or not re.fullmatch('[A-Za-z0-9_-]{1,128}',session):
        raise RuntimeError('Invalid frozen resume identity')
    values=[session,checkpoint,str(Path(veto).resolve())]
    if any('\n' in v or '\r' in v for v in values) or Path(veto).exists() or Path(veto).is_symlink():
        raise RuntimeError('External stop or invalid permit path')
    target=Path(path)
    if target.exists() or target.is_symlink():
        raise RuntimeError('Permit already exists; no authority renewal')
    fd,temporary=tempfile.mkstemp(prefix='.resume_permit_',dir=target.parent)
    try:
        with os.fdopen(fd,'w',encoding='utf-8') as stream:
            stream.write('PIPER_FROZEN_RESUME_PERMIT_V1\n'+'\n'.join(values)+'\n'+str(time.monotonic_ns())+'\n')
            stream.flush();os.fsync(stream.fileno())
        os.link(temporary,target)  # Atomic no-clobber publication; cannot renew an existing permit.
        os.unlink(temporary)
        directory=os.open(target.parent,os.O_RDONLY|os.O_DIRECTORY)
        try: os.fsync(directory)
        finally: os.close(directory)
    except BaseException:
        if Path(temporary).exists(): os.unlink(temporary)  # Exact exclusive new temp only.
        raise


def save(path, result):
    path = Path(path)
    temporary = path.with_name(path.name + '.tmp')
    with temporary.open('w') as stream:
        json.dump(result, stream, indent=2)
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(path)


class StableFeedback:
    """Require fresh, fault-free CAN mode and a settled measured six-axis pose."""
    def __init__(self):
        self.joints_at = self.status_at = None
        self.positions = self.anchor = None
        self.stable_since = None
        self.fault = None

    def status(self, message, now):
        if (message.ctrl_mode != 1 or message.arm_status != 0 or
                message.err_code != 0 or message.teach_status != 0):
            self.fault = 'CONTROLLER_NOT_NORMAL_CAN_MODE_NO_AUTOMATIC_ENABLE_OR_CLEAR'
        self.status_at = now

    def joints(self, message, now):
        pairs = dict(zip(message.name, message.position))
        values = [pairs.get('joint' + str(i), float('nan')) for i in range(1, 7)]
        if not all(math.isfinite(value) for value in values):
            self.anchor = self.stable_since = None
            return
        if (self.anchor is None or self.joints_at is None or now - self.joints_at > .25 or
                max(abs(a-b) for a, b in zip(values, self.anchor)) > .01):
            self.anchor, self.stable_since = values, now
        self.positions, self.joints_at = values, now

    def ready(self, now):
        return (not self.fault and self.joints_at is not None and self.status_at is not None and
                now - self.joints_at <= .25 and now - self.status_at <= .25 and
                self.stable_since is not None and now - self.stable_since >= 3.)


def ros_task(args):
    import rclpy
    from rclpy.qos import QoSProfile, ReliabilityPolicy
    rclpy.init()
    node = rclpy.create_node('cube_can_resume_' + args.action)
    subscriptions = []
    try:
        from sensor_msgs.msg import JointState
        from piper_msgs.msg import PiperStatusMsg
        feedback = StableFeedback()
        subscriptions.append(node.create_subscription(JointState, '/joint_states',
            lambda msg: feedback.joints(msg, time.monotonic()),
            QoSProfile(depth=1, reliability=ReliabilityPolicy.BEST_EFFORT)))
        subscriptions.append(node.create_subscription(PiperStatusMsg, '/arm_status',
            lambda msg: feedback.status(msg, time.monotonic()), 1))
        deadline = time.monotonic() + 20.
        while time.monotonic() < deadline:
            rclpy.spin_once(node, timeout_sec=.05)
            if Path(args.veto).exists():
                feedback.fault = 'EXTERNAL_STOP_LATCHED'
            if feedback.fault:
                break
            if feedback.ready(time.monotonic()):
                if args.permit:
                    decision=classify(args.prior_log_dir,args.checkpoint)
                    if not decision['eligible'] or decision.get('resume_kind')!='frozen_model' or decision['checkpoint']!=private_checkpoint(args.checkpoint):
                        raise RuntimeError('Prior CAN/phase/model authority did not pass')
                    write_resume_permit(args.permit,args.session,args.checkpoint,args.veto)
                save(args.result, {'success': True, 'measured_joints': feedback.positions,
                    'motion_commands': 0, 'stable_s': 3, 'no_error_clear_or_mode_switch': True})
                return 0
        save(args.result, {'success': False, 'reason': feedback.fault or 'FRESH_SETTLED_FEEDBACK_TIMEOUT',
                           'motion_commands': 0})
        return 2
    finally:
        node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='action', required=True)
    p = sub.add_parser('classify')
    p.add_argument('--log-dir', required=True)
    p.add_argument('--result', required=True)
    p.add_argument('--prior-checkpoint',default='')
    p.add_argument('--return-intent',default='')
    p.add_argument('--session',default='')
    p.add_argument('--scene-sha',default='')
    p = sub.add_parser('verify')
    p.add_argument('--result', required=True)
    p.add_argument('--veto', required=True)
    p.add_argument('--permit',default='')
    p.add_argument('--session',default='')
    p.add_argument('--checkpoint',default='')
    p.add_argument('--prior-log-dir',default='')
    args = parser.parse_args()
    if args.action == 'classify':
        result = classify(args.log_dir,args.prior_checkpoint,args.return_intent,args.session,args.scene_sha)
        save(args.result, result)
        print(json.dumps(result))
        return 0 if result['eligible'] else 2
    return ros_task(args)


if __name__ == '__main__':
    raise SystemExit(main())
