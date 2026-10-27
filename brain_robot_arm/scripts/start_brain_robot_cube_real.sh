#!/usr/bin/env bash
# Protected real-arm purple-cube visual search.
set -Eeuo pipefail

ROS_SETUP=/opt/ros/humble/setup.bash
PIPER_WS="${PIPER_ROS_WS:-$HOME/piper_ros}"
APP_WS="${BRAIN_ROBOT_WS:-$HOME/piper_ws}"
CAMERA_WS="${BRAIN_ROBOT_CAMERA_WS:-$HOME/ros2_ws}"
LOG_ROOT="${BRAIN_ROBOT_LOG_DIR:-$HOME/brain_robot_logs}"
LOG_DIR=""
MANAGED_LOG_DIR=""
LOG_MAX_MB="${BRAIN_ROBOT_LOG_MAX_MB:-20}"
LOG_TOTAL_MAX_MB="${BRAIN_ROBOT_LOG_TOTAL_MAX_MB:-100}"
MIN_FREE_MB="${BRAIN_ROBOT_MIN_FREE_MB:-2048}"
WAIT_SECONDS="${BRAIN_ROBOT_WAIT_SECONDS:-45}"
AUTO_START="${BRAIN_ROBOT_AUTO_START:-1}"
STARTUP_CHECK_ONLY="${BRAIN_ROBOT_STARTUP_CHECK_ONLY:-0}"
RESUME_CURRENT_POSE="${BRAIN_ROBOT_RESUME_CURRENT_POSE:-0}"
CAN_AUTO_RESUME="${BRAIN_ROBOT_CAN_AUTO_RESUME:-1}"
CAN_RESUME_MAX="${BRAIN_ROBOT_CAN_RESUME_MAX:-unlimited}"
DEPTH_ONLY_TARGET="${BRAIN_ROBOT_DEPTH_ONLY_TARGET:-0}"
STOP_AFTER_TARGET_ACQUIRED="${BRAIN_ROBOT_STOP_AFTER_TARGET_ACQUIRED:-0}"
P4_OPEN_LOOP="${BRAIN_ROBOT_P4_OPEN_LOOP:-0}"
P4_PLAN_ONLY="${BRAIN_ROBOT_P4_PLAN_ONLY:-1}"
P4_TARGET_CONFIG="${BRAIN_ROBOT_P4_TARGET_CONFIG:-}"
P4_GRIPPER_TEST_ONLY="${BRAIN_ROBOT_P4_GRIPPER_TEST_ONLY:-0}"
GENTLE_GRIPPER="${BRAIN_ROBOT_GENTLE_GRIPPER:-1}"
PIDS=()
LOG_GUARD_PID=""
CAMERA_HEALTH_PID=""
CAN_HEALTH_PID=""
CAN_RECOVERY_PID=""
MOTION_HANDSHAKE_PID=""
TRIGGER_REPLY_PID=""
CAMERA_STARTED_BY_SCRIPT=0
DISABLE_REQUESTED=0
MOTION_ARMED=0
SUCCESSFUL_CYCLE_COMPLETE=0
PICK_PLACE_COMPLETE=0
STARTUP_SESSION_ACTIVE=0
STARTUP_SESSION_PID=""
STARTUP_SESSION_STATE=""
STARTUP_SESSION_OWNER_PID=""
SUPPORT_SCENE_CONFIG=""
SUPPORT_SCENE_SHA256=""
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
RUNTIME_RECOVERY_HELPER="$SCRIPT_DIR/piper_runtime_can_resume.py"
RETURN_RECOVERY_HELPER="$SCRIPT_DIR/piper_return_zero_resume.py"
MOTION_HANDSHAKE_HELPER="$SCRIPT_DIR/piper_motion_handshake.py"
TRIGGER_REPLY_HELPER="$SCRIPT_DIR/piper_trigger_reply.py"
RUNTIME_STOP_OBSERVER="$APP_WS/install/brain_robot_pick_place/lib/brain_robot_pick_place/can_stop_observer"
unset BRAIN_ROBOT_FROZEN_RESUME_SESSION BRAIN_ROBOT_FROZEN_RESUME_INPUT BRAIN_ROBOT_FROZEN_RESUME_OUTPUT
unset BRAIN_ROBOT_FROZEN_RESUME_PERMIT BRAIN_ROBOT_FROZEN_RESUME_VETO
DDS_PROFILE="${BRAIN_ROBOT_DDS_PROFILE:-$SCRIPT_DIR/fastdds_udp_only.xml}"

# Fast DDS shared-memory locks can survive an interrupted or disk-full run and
# block node construction before the PiPER process even opens its CAN socket.
# This single-host stack needs no SHM transport; force the supported UDPv4
# transport for every child so stale /dev/shm state cannot stall one-key start.
[[ -r "$DDS_PROFILE" ]] || {
  echo "[错误] Fast DDS UDP-only 配置不存在：$DDS_PROFILE" >&2
  exit 1
}
export FASTRTPS_DEFAULT_PROFILES_FILE="$DDS_PROFILE"

fail() { echo "[错误] $*" >&2; exit 1; }
validate_auto_start_mode() {
  case "$AUTO_START" in
    1|true|yes) return 0 ;;
    *) fail "按键待机模式已移除；请去掉 BRAIN_ROBOT_AUTO_START=0。此入口仅自动抓取，尚未启动设备。" ;;
  esac
}
# Never reinterpret an old standby command as permission to move.
validate_auto_start_mode
[[ "$STARTUP_CHECK_ONLY" == 0 || "$STARTUP_CHECK_ONLY" == 1 ]] ||
  fail "启动核验标志只接受0或1；尚未启动设备。"
validate_current_pose_resume_mode() {
  [[ "$RESUME_CURRENT_POSE" == "0" || "$RESUME_CURRENT_POSE" == "1" ]] ||
    fail "当前姿态接续标志只接受0或1；尚未启动设备。"
  if [[ "$RESUME_CURRENT_POSE" == "1" ]]; then
    [[ "$P4_OPEN_LOOP" == "0" && "$P4_GRIPPER_TEST_ONLY" == "0" &&
       "$DEPTH_ONLY_TARGET" == "0" && "$STOP_AFTER_TARGET_ACQUIRED" == "0" ]] ||
      fail "当前姿态接续仅用于原RGB-D完整抓取，不与P4/仅夹爪/只搜索模式混用。"
  fi
}
validate_current_pose_resume_mode
acquire_instance_lock() {
  local lock_root="${XDG_RUNTIME_DIR:-$HOME/.cache}/brain_robot"
  local wait_for_instance="${BRAIN_ROBOT_INSTANCE_WAIT:-1}" lock_status
  [[ "$wait_for_instance" == 0 || "$wait_for_instance" == 1 ]] ||
    fail "启动等待标志只接受0或1；尚未启动设备。"
  command -v flock >/dev/null 2>&1 || fail "未找到 flock，无法防止重复启动。"
  mkdir -p -- "$lock_root" || fail "无法创建一键启动锁目录。"
  exec {INSTANCE_LOCK_FD}>"$lock_root/cube_real.lock" || fail "无法打开一键启动锁。"
  if flock -n "$INSTANCE_LOCK_FD"; then return 0; else lock_status=$?; fi
  (( lock_status == 1 )) || fail "启动锁检查失败；尚未启动设备。"
  [[ "$wait_for_instance" == 1 ]] ||
    fail "已有一键脚本或其子进程在运行；请先正常停止旧实例，不要重复启动。"
  echo "[等待] 旧任务仍在运行或清理；本命令会在其退出后自动启动，不会并发控制。"
  echo "[等待] 无需反复输入命令；按 Ctrl+C 可取消本次等待。"
  while true; do
    if flock -w 5 "$INSTANCE_LOCK_FD"; then
      echo "[继续] 旧实例已退出、启动锁已释放；开始本次正常启动检查。"
      return 0
    else
      lock_status=$?
    fi
    (( lock_status == 1 )) || fail "等待启动锁时发生错误；尚未启动设备。"
    echo "[等待] 旧任务尚未释放控制权，继续等待；尚未启动本次设备进程。"
  done
}
# Serialize repeated invocations before ROS setup, cleanup traps or devices.
# Control children retain this lock, including after an interrupted parent.
# The display-only group explicitly closes its copy in start_group below.
acquire_instance_lock

validate_p4_mode() {
  [[ "$P4_GRIPPER_TEST_ONLY" == "0" || "$P4_GRIPPER_TEST_ONLY" == "1" ]] || fail "夹爪测试标志只接受0或1。"
  if [[ "$P4_GRIPPER_TEST_ONLY" == "1" ]]; then
    [[ "$P4_OPEN_LOOP" == "1" && "$P4_PLAN_ONLY" == "0" ]] || fail "仅夹爪测试需显式P4=1/PLAN_ONLY=0。"
    [[ "$AUTO_START" == "1" || "$AUTO_START" == "true" || "$AUTO_START" == "yes" ]] || fail "仅夹爪测试不进入手动六轴菜单。"
  fi
  [[ "$P4_OPEN_LOOP" == "0" ]] && return 0
  [[ "$P4_OPEN_LOOP" == "1" ]] || fail "P4_OPEN_LOOP 只接受0或1。"
  [[ "$P4_PLAN_ONLY" == "0" || "$P4_PLAN_ONLY" == "1" ]] || fail "P4_PLAN_ONLY 只接受0或1。"
  [[ "$P4_GRIPPER_TEST_ONLY" == "1" || -r "$P4_TARGET_CONFIG" ]] || fail "P4需显式指定可读的冻结目标文件。"
  [[ "$DEPTH_ONLY_TARGET" == "0" && "$STOP_AFTER_TARGET_ACQUIRED" == "0" ]] ||
    fail "P4不可混用depth-only或只搜索模式。"
  export BRAIN_ROBOT_P4_OPEN_LOOP=1 BRAIN_ROBOT_P4_PLAN_ONLY="$P4_PLAN_ONLY"
  export BRAIN_ROBOT_P4_TARGET_CONFIG="$P4_TARGET_CONFIG"
  export BRAIN_ROBOT_P4_GRIPPER_TEST_ONLY="$P4_GRIPPER_TEST_ONLY"
}
cleanup() {
  # A failing camera helper or interrupted wait must not skip owned-group cleanup.
  set +e
  trap - EXIT
  # Finish cleanup on repeat signals; helpers retain their own signal handling.
  trap ':' INT TERM USR1
  stop_can_recovery_worker
  stop_motion_handshake_worker
  stop_trigger_reply_worker
  if (( ${PICK_PLACE_COMPLETE:-0} && ! SUCCESSFUL_CYCLE_COMPLETE )); then
    echo; echo "[结果] 方块抓取、放回和撤离已完成；回零/失能收尾尚未完成。"
  fi
  if (( SUCCESSFUL_CYCLE_COMPLETE )); then
    echo; echo "[完成] 成功路径已安全回位并失能；仅清理本脚本进程。"
  elif (( DISABLE_REQUESTED || MOTION_ARMED )); then
    echo; echo "[保护] 异常退出或运动已启动；停止控制输出并保持当前位置，不自动发起零点复位。"
    # A fault/timeout must not create an unexpected long trajectory.  The
    # explicit 0 command remains the only zero-reset entry point.
    if [[ "$P4_GRIPPER_TEST_ONLY" != "1" ]]; then
      timeout -k 2s 5s ros2 service call /visual_search_controller/stop std_srvs/srv/Trigger "{}" >/dev/null 2>&1 || true
    fi
    timeout -k 2s 5s ros2 service call /servo_node/stop_servo std_srvs/srv/Trigger "{}" >/dev/null 2>&1 || true
    timeout -k 2s 5s ros2 service call /piper_jog_adapter/disarm std_srvs/srv/Trigger "{}" >/dev/null 2>&1 || true
    echo "[保护] 未发送 DisableArm；PiPER 保持使能，等待操作者确认。"
  else
    echo; echo "[保持] 未收到 Ctrl+C；不发送 PiPER 失能命令。"
  fi
  # Stop/disarm above remain immediate. Keep the executor alive briefly for
  # the CAN guard's real receipt, rather than killing its DDS subscriber while
  # the guard's publisher is still discovering it. This never authorizes resume.
  wait_for_can_stop_delivery || true
  echo "[关闭] 停止本脚本启动的视觉、相机和驱动进程..."
  if [[ -n "$CAMERA_HEALTH_PID" ]]; then
    kill "$CAMERA_HEALTH_PID" 2>/dev/null || true
  fi
  if [[ -n "$CAN_HEALTH_PID" ]]; then
    kill "$CAN_HEALTH_PID" 2>/dev/null || true
  fi
  if (( CAMERA_STARTED_BY_SCRIPT )); then
    stop_rgb_camera || true
    stop_astra_camera || true
  fi
  for pid in "${PIDS[@]:-}"; do kill -TERM -- "-$pid" 2>/dev/null || true; done
  sleep 1
  for pid in "${PIDS[@]:-}"; do kill -KILL -- "-$pid" 2>/dev/null || true; done
  if [[ -n "$LOG_GUARD_PID" ]]; then
    kill "$LOG_GUARD_PID" 2>/dev/null || true
  fi
  wait 2>/dev/null || true
  echo "[完成] 一键流程已停止。"
}
if [[ -n "${CONDA_PREFIX:-}" ]] && command -v conda >/dev/null 2>&1; then
  eval "$(conda shell.bash hook)"
  while [[ -n "${CONDA_PREFIX:-}" ]]; do conda deactivate; done
fi
[[ -f "$ROS_SETUP" && -f "$PIPER_WS/install/setup.bash" && -f "$APP_WS/install/setup.bash" ]] ||
  fail "ROS2、PiPER 或应用工作空间尚未就绪。"
set +u
source "$ROS_SETUP"
source "$PIPER_WS/install/setup.bash"
source "$APP_WS/install/setup.bash"
if [[ -f "$CAMERA_WS/install/setup.bash" ]]; then
  source "$CAMERA_WS/install/setup.bash"
fi
set -u

check_support_scene_config() {
  [[ "$P4_GRIPPER_TEST_ONLY" != "1" ]] || return 0
  local prefix digest
  prefix=$(ros2 pkg prefix brain_robot_ball_pick) || fail "无法定位实体支撑面配置。"
  SUPPORT_SCENE_CONFIG="$prefix/share/brain_robot_ball_pick/config/support_scene_real.json"
  [[ -r "$SUPPORT_SCENE_CONFIG" ]] || fail "缺少实体支撑面配置；尚未启动设备。"
  digest=$(sha256sum -- "$SUPPORT_SCENE_CONFIG") || fail "无法校验实体支撑面配置。"
  SUPPORT_SCENE_SHA256="${digest%% *}"
  env PYTHONNOUSERSITE=1 timeout -k 2s 10s ros2 run brain_robot_pick_place apply_support_scene.py \
    validate --scene "$SUPPORT_SCENE_CONFIG" --expected-sha256 "$SUPPORT_SCENE_SHA256" || \
    fail "实体支撑面几何尚未核准或配置无效；尚未启动设备。"
}

apply_support_scene() {
  [[ "$P4_GRIPPER_TEST_ONLY" != "1" ]] || return 0
  local checker rc=0 last_notice=$SECONDS
  echo "[地图] 加载实体支撑面并核对 MoveIt 几何回读..."
  # Each request wait is finite; a temporary read/discovery delay is not a
  # failed task. Manage this group so health checks and signal traps stay live.
  start_group support_scene env PYTHONNOUSERSITE=1 ros2 run brain_robot_pick_place apply_support_scene.py \
    apply --scene "$SUPPORT_SCENE_CONFIG" --expected-sha256 "$SUPPORT_SCENE_SHA256" \
    --timeout 15 --wait-for-services --report "$LOG_DIR/support_scene.json"
  checker="${PIDS[${#PIDS[@]}-1]}"
  while kill -0 "$checker" 2>/dev/null; do
    center_process_healthy || fail "场景核验等待时控制栈退出；不进入自动运动。"
    if [[ -n "${RUNTIME_SUPERVISOR_DIR:-}" && -f "$RUNTIME_SUPERVISOR_DIR/external_stop.json" ]]; then
      fail "场景核验期间收到外部停止；不进入自动运动。"
    fi
    if (( SECONDS-last_notice >= 5 )); then
      echo "[等待] 场景握手尚未完成，保留启动过程；未放行运动。"
      tail -n 1 -- "$LOG_DIR/support_scene.log"
      last_notice=$SECONDS
    fi
    sleep .1
  done
  wait "$checker" || rc=$?
  cat -- "$LOG_DIR/support_scene.log"
  center_process_healthy || fail "场景核验后控制栈退出；不进入自动运动。"
  (( rc == 0 )) || fail "MoveIt 实体支撑面加载或几何回读失败；不进入自动运动。"
}

check_center_python_environment() {
  [[ "$P4_OPEN_LOOP" == "0" && "$DEPTH_ONLY_TARGET" == "0" ]] || return 0
  local prefix
  prefix=$(ros2 pkg prefix brain_robot_pick_place) || fail "无法定位中心节点。"
  # Match the centre node's isolated environment; do not hide user packages
  # from the PiPER driver or change/uninstall the user's NumPy installation.
  env PYTHONNOUSERSITE=1 timeout -k 2s 10s python3 -c \
    'import sys; sys.path.insert(0, sys.argv[1]); from cube_center_node import center_observation; import numpy, cv2; print("[中心环境] NumPy", numpy.__version__, "OpenCV", cv2.__version__)' \
    "$prefix/lib/brain_robot_pick_place" || fail "几何中心Python依赖检查失败；尚未启动设备。"
}

verify_moveit_scene_runtime() {
  # Local, same-version PSM build: only the first scene snapshot lock differs.
  # Do not replace /opt/ros, globally preload libraries, or silently fall back.
  MOVEIT_SCENE_PATCH_DIR="$APP_WS/runtime_patches/moveit_psm_2_5_9/lib"
  local library="$MOVEIT_SCENE_PATCH_DIR/libmoveit_planning_scene_monitor.so.2.5.9" digest
  [[ -r "$library" ]] || fail "缺少配套 MoveIt 首帧场景锁修复库；尚未启动设备。"
  digest=$(sha256sum -- "$library") || fail "无法核验 MoveIt 场景库。"
  [[ "${digest%% *}" == "7bcaa6a044fa6a366ffad3c2f463df81ca990418cc12db26343183b185cd32a2" ]] ||
    fail "MoveIt 场景修复库校验不符；不启动设备。"
  digest=$(sha256sum -- /opt/ros/humble/lib/libmoveit_planning_scene_monitor.so.2.5.9) ||
    fail "系统 MoveIt 版本不符；不使用旧版本局部补丁。"
  [[ "${digest%% *}" == "844e7539c1fea6f2fd6ab6281f464bfedde7d739035b6efd9465712cb535532d" ]] ||
    fail "系统 MoveIt 已变化；须重新验证补丁，尚未启动设备。"
}

center_process_healthy() {
  if [[ "${STARTUP_SESSION_ACTIVE:-0}" == 1 &&
        "$BASHPID" == "${STARTUP_SESSION_OWNER_PID:-}" ]] &&
    ! kill -0 "$STARTUP_SESSION_PID" 2>/dev/null; then
    echo "[启动检查故障] 共享只读核验器已退出；不进入运动。" >&2
    return 1
  fi
  if [[ -n "${CAMERA_HEALTH_PID:-}" ]] && ! kill -0 "$CAMERA_HEALTH_PID" 2>/dev/null; then
    echo "[相机故障] 相机监测进程已退出；停止任务，不把监测器故障误判为相机无帧。" >&2
    return 1
  fi
  if [[ -n "${RUNTIME_STOP_OBSERVER_PID:-}" ]] &&
    ! kill -0 "$RUNTIME_STOP_OBSERVER_PID" 2>/dev/null; then
    echo "[控制栈故障] 外部停止观察器已退出；停止输出，不自动续跑。" >&2
    return 1
  fi
  # DDS discovery can briefly retain a dead node. Check this launch's own
  # terminal process records, including outside the RGB centre mode.
  if [[ -f "$LOG_DIR/visual_stack.log" ]] &&
    grep -Eq '\[ERROR\].*\[(servo_node_main|move_group|piper_jog_adapter\.py|measured_joint_state_relay|visual_search_controller|grasp_lift_executor|robot_state_publisher)-[0-9]+\]: process has died' "$LOG_DIR/visual_stack.log"; then
    echo "[控制栈故障] 必要控制进程已退出；停止本轮，不自动重启或继续运动。" >&2
    return 1
  fi
  [[ "$P4_OPEN_LOOP" == "0" && "$DEPTH_ONLY_TARGET" == "0" ]] || return 0
  if [[ -f "$LOG_DIR/visual_stack.log" ]] &&
    grep -Eq '\[ERROR\].*\[cube_center_node\.py-[0-9]+\]: process has died' "$LOG_DIR/visual_stack.log"; then
    echo "[中心故障] 几何中心节点已退出；不能继续靠近/夹取，请查看本轮 visual_stack.log。" >&2
    return 1
  fi
  return 0
}

wait_for() {
  local kind="$1" name="$2" deadline=$((SECONDS + WAIT_SECONDS))
  while (( SECONDS < deadline )); do
    center_process_healthy || fail "必要感知节点退出。"
    timeout -k 2s 5s ros2 "$kind" list 2>/dev/null | grep -Fxq "$name" && return 0
    sleep 1
  done
  fail "等待 $name 超时。"
}

wait_for_startup_graph() {
  local tag="$1" checker rc round=0 started=$SECONDS
  shift
  [[ -r "$SCRIPT_DIR/check_startup_graph.py" ]] || fail "缺少批量只读就绪核验程序。"
  center_process_healthy || fail "必要控制或感知节点已退出。"
  # One direct DDS graph observer for the entire batch, no repeated ROS CLI
  # daemon/discovery. Keep parent health/stop handling active while it waits.
  while true; do
  rc=0
  round=$((round + 1))
  if [[ "${STARTUP_SESSION_ACTIVE:-0}" == 1 ]]; then
    start_group "$tag" env PYTHONNOUSERSITE=1 OPENBLAS_NUM_THREADS=1 \
      timeout -k 2s "$((WAIT_SECONDS + 5))s" /usr/bin/python3 \
      "$SCRIPT_DIR/check_startup_session.py" query --state "$STARTUP_SESSION_STATE" \
      --pid "$STARTUP_SESSION_PID" --timeout "$WAIT_SECONDS" "$@"
  else
    start_group "$tag" env PYTHONNOUSERSITE=1 OPENBLAS_NUM_THREADS=1 \
      timeout -k 2s "$((WAIT_SECONDS + 5))s" /usr/bin/python3 \
      "$SCRIPT_DIR/check_startup_graph.py" --timeout "$WAIT_SECONDS" "$@"
  fi
  checker="${PIDS[${#PIDS[@]}-1]}"
  while kill -0 "$checker" 2>/dev/null; do
    center_process_healthy || fail "等待就绪时必要控制或感知节点退出。"
    sleep .1
  done
  wait "$checker" || rc=$?
  cat -- "$LOG_DIR/$tag.log"
  center_process_healthy || fail "就绪核验后必要控制或感知节点退出。"
  (( rc == 0 )) && return 0
  # Exit 2 is only retryable with a valid CURRENT not-ready report. Keep the
  # same control stack and shared passive observer; do not restart devices,
  # accumulate earlier readiness, or retry a crashed/timed-out checker.
  if (( rc == 2 )) && /usr/bin/python3 - "$LOG_DIR/$tag.log" <<'PY'
import json
import sys
try:
    with open(sys.argv[1]) as stream:
        report = json.load(stream)
    missing = report['missing']
    pending = (
        report['success'] is False and type(report['motion_commands']) is int
        and report['motion_commands'] == 0 and isinstance(missing, dict)
        and set(('nodes', 'services')).issubset(missing)
        and all(isinstance(values, list) for values in missing.values())
        and any(missing[key] for key in ('nodes', 'services'))
        and all(not values for key, values in missing.items()
                if key not in ('nodes', 'services'))
        and all(isinstance(name, str) and name.startswith('/')
                for key in ('nodes', 'services') for name in missing[key]))
except (OSError, ValueError, KeyError, TypeError):
    pending = False
raise SystemExit(0 if pending else 1)
PY
  then
    echo "[等待] $tag 组件尚未就绪，已等 $((SECONDS - started)) 秒（检查 $round 次）；保留当前启动过程，继续等待。"
    continue
  fi
  (( rc == 0 )) || fail "批量就绪核验失败：$tag（返回码 $rc）；不进入运动。"
  done
}

wait_for_joint_feedback() {
  local topic="$1"
  if [[ "${STARTUP_SESSION_ACTIVE:-0}" == 1 ]]; then
    startup_session_query "$WAIT_SECONDS" --joint "$topic" && return 0
    fail "等待 $topic 的连续新鲜六轴反馈超时；拒绝进入运动流程。"
  fi
  [[ -r "$SCRIPT_DIR/check_joint_feedback.py" ]] || fail "缺少只读反馈核验程序：$SCRIPT_DIR/check_joint_feedback.py"
  # A single typed subscriber bypasses ROS CLI daemon/type discovery. Keep the
  # feedback gate: complete finite axes, advancing fresh stamps and continuity.
  PYTHONNOUSERSITE=1 OPENBLAS_NUM_THREADS=1 timeout -k 2s "$((WAIT_SECONDS + 5))s" \
    /usr/bin/python3 "$SCRIPT_DIR/check_joint_feedback.py" \
    --topic "$topic" --timeout "$WAIT_SECONDS" && return 0
  fail "等待 $topic 的连续新鲜六轴反馈超时；拒绝进入运动流程。"
}

wait_for_tf_validated_pointcloud() {
  if [[ "${STARTUP_SESSION_ACTIVE:-0}" == 1 ]]; then
    # This real profile disables the wrist cloud. Perform its original
    # live robot-TF fallback directly, without waiting on the silent cloud gate.
    startup_session_query "$WAIT_SECONDS" --tf && return 0
    fail "未收到原TF心跳；不进入运动。"
  fi
  local deadline=$((SECONDS + WAIT_SECONDS)) result
  while (( SECONDS < deadline )); do
    result=$(timeout -k 2s 3s ros2 topic echo --once \
      --qos-reliability reliable \
      --qos-durability transient_local \
      /brain_robot_vision/tf_gate_diagnostic 2>&1) || result=""
    if grep -Fq 'state=FORWARDED' <<<"$result"; then
      return 0
    fi
    # The real profile intentionally disables the wrist point-cloud input to
    # Octomap. Validate the actual camera TF directly instead of requiring a
    # cloud frame that the camera may not publish.
    local robot_tf_result
    # The wrist cloud is deliberately disconnected from Octomap.  Its
    # diagnostic topic may therefore stay silent; the only required startup
    # condition here is a live robot TF edge backed by the continuous
    # /piper_moveit_joint_states gate above.  Camera image/info gates already
    # prove the optical stream is present, and target transforms are checked
    # again by the controller before any target motion.
    robot_tf_result=$(timeout -k 2s 4s ros2 topic echo --once /tf 2>&1) || robot_tf_result=""
    if grep -Fq 'frame_id: base_link' <<<"$robot_tf_result" \
      && grep -Fq 'child_frame_id: link1' <<<"$robot_tf_result"; then
      return 0
    fi
    sleep 1
  done
  fail "未收到相机到基座的可用 TF 心跳；实体腕部点云不会写入 Octomap。请查看 /brain_robot_vision/tf_gate_diagnostic。"
}

wait_for_filtered_pointcloud() {
  # Real mode intentionally disables MoveIt's Octomap updater because the
  # depth camera is mounted on the moving gripper.  The TF-gated cloud is
  # already checked by wait_for_tf_validated_pointcloud and is used only as a
  # freshness heartbeat by the visual controller.
  return 0
}

trim_application_logs() {
  # Never traverse the historical root or a caller-supplied evidence directory.
  [[ -n "${MANAGED_LOG_DIR:-}" && "$LOG_DIR" == "$MANAGED_LOG_DIR" &&
     "$LOG_DIR" != "$LOG_ROOT" ]] || return 1
  find "$LOG_DIR" -type f \( -name '*.log' -o -name '*.log.*' \) \
    -size +"${LOG_MAX_MB}M" -exec truncate -s 0 {} \; 2>/dev/null || true
  local total_bytes budget_bytes modified logfile size
  budget_bytes=$((LOG_TOTAL_MAX_MB * 1024 * 1024))
  # Count only eligible text logs, not PNGs, bags or unrelated evidence.
  total_bytes=$(find "$LOG_DIR" -type f \( -name '*.log' -o -name '*.log.*' \) \
    -printf '%s\n' 2>/dev/null | awk '{s += $1} END {printf "%.0f\n", s+0}')
  if (( total_bytes <= budget_bytes )); then return 0; fi
  # One finite oldest-first pass; concurrent writers cannot create an endless loop.
  while IFS=$'\t' read -r -d '' modified logfile; do
    [[ -f "$logfile" && ! -L "$logfile" ]] || continue
    size=$(stat -c %s -- "$logfile" 2>/dev/null) || continue
    (( size > 0 )) || continue
    truncate -s 0 -- "$logfile" 2>/dev/null || continue
    total_bytes=$((total_bytes - size))
    if (( total_bytes <= budget_bytes )); then break; fi
  done < <(find "$LOG_DIR" -type f \( -name '*.log' -o -name '*.log.*' \) \
    -size +0c -printf '%T@\t%p\0' 2>/dev/null | sort -zn)
  return 0
}

prepare_logs() {
  [[ "$LOG_MAX_MB" =~ ^[1-9][0-9]*$ && "$LOG_TOTAL_MAX_MB" =~ ^[1-9][0-9]*$ ]] ||
    fail "日志容量必须为正整数 MB。"
  mkdir -p -- "$LOG_ROOT" || fail "无法创建日志根目录。"
  LOG_ROOT="$(cd -- "$LOG_ROOT" && pwd -P)" || fail "无法解析日志根目录。"
  LOG_DIR=$(mktemp -d "$LOG_ROOT/cube_real_$(date +%Y%m%d_%H%M%S)_XXXXXX") ||
    fail "无法创建本次独立日志目录。"
  MANAGED_LOG_DIR="$LOG_DIR"
  export BRAIN_ROBOT_LOG_DIR="$LOG_DIR"
  export ROS_LOG_DIR="$LOG_DIR/ros"
  mkdir -p -- "$ROS_LOG_DIR"
  export BRAIN_ROBOT_RECOVERY_JOURNAL="$LOG_DIR/runtime_recovery.journal"
  printf '%s\n' "$SUPPORT_SCENE_SHA256" > "$LOG_DIR/support_scene.sha256"
  if [[ -n "${BRAIN_ROBOT_FROZEN_RESUME_SESSION:-}" ]]; then
    export BRAIN_ROBOT_FROZEN_RESUME_OUTPUT="$LOG_DIR/frozen_model.checkpoint"
    export BRAIN_ROBOT_FROZEN_RESUME_INPUT="${FROZEN_RESUME_INPUT:-}"
    export BRAIN_ROBOT_FROZEN_RESUME_PERMIT="$LOG_DIR/frozen_resume.permit"
  fi
  if [[ -n "${RUNTIME_SUPERVISOR_DIR:-}" ]]; then
    printf '%s\n' "$LOG_DIR" > "$RUNTIME_SUPERVISOR_DIR/attempt_${RUNTIME_ATTEMPT}.logdir"
  fi
  echo "[日志] 本次独立目录：$LOG_DIR（不会清理历史目录）"
}

start_log_guard() {
  (
    while true; do
      trim_application_logs
      sleep 30
    done
  ) &
  LOG_GUARD_PID="$!"
}

available_root_mb() {
  df --output=avail -BM / | tail -n 1 | tr -dc '0-9'
}

check_disk_headroom() {
  local available_mb usage
  available_mb=$(available_root_mb)
  usage=$(df --output=pcent / | tail -n 1 | tr -dc '0-9')
  if (( available_mb < MIN_FREE_MB )); then
    echo "[错误] 根分区仅剩 ${available_mb} MB（使用率 ${usage}%）；至少需要 ${MIN_FREE_MB} MB 才启动。"
    echo "[提示] 先运行 ~/clean_disk_space.sh；如提示系统日志未清理，首次运行 ~/install_brain_robot_log_maintenance.sh。"
    exit 1
  fi
  echo "[磁盘] 根分区可用 ${available_mb} MB（使用率 ${usage}%）。"
}

start_group() {
  local tag="$1"
  shift
  local logfile="$LOG_DIR/${tag}.log"
  : > "$logfile"
  # The log guard truncates this inode in place. O_APPEND prevents the next
  # write from seeking to the old offset and creating a NUL-filled sparse gap.
  if [[ "$tag" == debug_image_view ]]; then
    (
      # A surviving ROS CLI/image window cannot control the arm and must not
      # strand the hardware-instance lock after its supervisor has exited.
      # Close only this child's inherited descriptor, never unlock/delete the
      # shared inode or close the supervisor/control children's descriptors.
      if [[ "${INSTANCE_LOCK_FD:-}" =~ ^[0-9]+$ ]]; then
        exec {INSTANCE_LOCK_FD}>&-
      fi
      exec setsid "$@"
    ) >>"$logfile" 2>&1 &
  else
    setsid "$@" >>"$logfile" 2>&1 &
  fi
  PIDS+=("$!")
  echo "[后台] ${tag} 日志：${logfile}"
}

startup_session_query() {
  local seconds="$1"
  shift
  center_process_healthy || return 3
  PYTHONNOUSERSITE=1 OPENBLAS_NUM_THREADS=1 timeout -k 2s "$((seconds + 3))s" \
    /usr/bin/python3 "$SCRIPT_DIR/check_startup_session.py" query \
    --state "$STARTUP_SESSION_STATE" --pid "$STARTUP_SESSION_PID" \
    --timeout "$seconds" "$@"
}

start_startup_session() {
  local deadline=$((SECONDS + WAIT_SECONDS))
  [[ -r "$SCRIPT_DIR/check_startup_session.py" ]] || fail "缺少共享启动核验器。"
  STARTUP_SESSION_STATE="$LOG_DIR/startup_session.json"
  start_group startup_session env PYTHONNOUSERSITE=1 OPENBLAS_NUM_THREADS=1 \
    /usr/bin/python3 "$SCRIPT_DIR/check_startup_session.py" serve --state "$STARTUP_SESSION_STATE"
  STARTUP_SESSION_PID="${PIDS[${#PIDS[@]}-1]}"
  # Only the startup worker owns this short-lived observer. Background guards
  # inherit shell variables but must not treat its planned exit as a fault.
  STARTUP_SESSION_OWNER_PID=$BASHPID
  STARTUP_SESSION_ACTIVE=1
  until [[ -f "$STARTUP_SESSION_STATE" ]]; do
    center_process_healthy || fail "共享启动核验器未启动。"
    (( SECONDS < deadline )) || fail "共享启动核验器初始化超时。"
    sleep .05
  done
}

stop_startup_session() {
  local deadline=$((SECONDS + 3)) pid="$STARTUP_SESSION_PID" item
  STARTUP_SESSION_ACTIVE=0
  [[ -n "$pid" ]] || return 0
  kill -TERM -- "-$pid" 2>/dev/null || true
  while kill -0 "$pid" 2>/dev/null && (( SECONDS < deadline )); do sleep .05; done
  if kill -0 "$pid" 2>/dev/null; then kill -KILL -- "-$pid" 2>/dev/null || true; fi
  wait "$pid" 2>/dev/null || true
  local -a remaining=()
  for item in "${PIDS[@]}"; do [[ "$item" == "$pid" ]] || remaining+=("$item"); done
  PIDS=("${remaining[@]}")
  STARTUP_SESSION_PID=""
}

check_startup_driver_mode() {
  local mode
  mode=$(startup_session_query 4 --gentle) ||
    fail "未确认原驱动温和夹爪参数；不进入运动。"
  [[ "$mode" == *'"parameter_value": true'* ]] || fail "当前驱动不是温和夹爪模式。"
  echo "$mode"
}

check_startup_final() {
  local -a requirements=("$@" --joint /joint_states --joint /piper_moveit_joint_states
                         --image /camera/depth/image_raw --tf)
  if [[ "$DEPTH_ONLY_TARGET" != 1 && "$DEPTH_ONLY_TARGET" != true && "$DEPTH_ONLY_TARGET" != yes ]]; then
    requirements+=(--image /camera/color/image_raw)
  fi
  if [[ "$P4_OPEN_LOOP" == 1 || "$GENTLE_GRIPPER" == 1 ]]; then requirements+=(--gentle); fi
  startup_session_query "$WAIT_SECONDS" "${requirements[@]}" ||
    fail "最终启动核验未同时满足当前新鲜数据与原图/反馈/TF/服务条件；不进入运动。"
}

startup_mark() {
  local name="$1" now=$SECONDS
  printf '[启动计时] phase=%s segment_s=%s total_s=%s\n' "$name" \
    "$((now - startup_previous))" "$((now - startup_started))"
  startup_previous=$now
}

astra_process_exists() {
  pgrep -f 'ros2 launch astra_camera astra\.launch\.py' >/dev/null 2>&1 ||
    pgrep -f 'component_container.*__node:=astra_camera_container' >/dev/null 2>&1
}

stop_astra_camera() {
  local pid pgid attempt
  pid=$(pgrep -fo 'ros2 launch astra_camera astra\.launch\.py' 2>/dev/null || true)
  if [[ -n "$pid" ]]; then
    pgid=$(ps -o pgid= -p "$pid" 2>/dev/null | tr -d ' ')
    # Only signal a process group when Astra was launched in its own session.
    # Otherwise, terminating the group could also terminate a user shell.
    if [[ "$pgid" == "$pid" ]]; then
      kill -TERM -- "-$pgid" 2>/dev/null || true
    else
      kill -TERM "$pid" 2>/dev/null || true
    fi
  fi
  pkill -TERM -f 'component_container.*__node:=astra_camera_container' \
    2>/dev/null || true
  for attempt in {1..10}; do
    astra_process_exists || return 0
    sleep 1
  done
  pkill -KILL -f 'ros2 launch astra_camera astra\.launch\.py' 2>/dev/null || true
  pkill -KILL -f 'component_container.*__node:=astra_camera_container' \
    2>/dev/null || true
}

start_astra_camera() {
  start_group astra_camera ros2 launch astra_camera astra.launch.py
  CAMERA_STARTED_BY_SCRIPT=1
}

rgb_camera_process_exists() {
  pgrep -f '/image_tools/cam2image([[:space:]]|$)' >/dev/null 2>&1 ||
    pgrep -f 'ros2 run image_tools cam2image([[:space:]]|$)' >/dev/null 2>&1
}

stop_rgb_camera() {
  pkill -TERM -f '/image_tools/cam2image([[:space:]]|$)' 2>/dev/null || true
  pkill -TERM -f 'ros2 run image_tools cam2image([[:space:]]|$)' 2>/dev/null || true
  local attempt
  for attempt in {1..5}; do
    rgb_camera_process_exists || return 0
    sleep 1
  done
  pkill -KILL -f '/image_tools/cam2image([[:space:]]|$)' 2>/dev/null || true
  pkill -KILL -f 'ros2 run image_tools cam2image([[:space:]]|$)' 2>/dev/null || true
}

start_rgb_camera() {
  start_group rgb_camera ros2 run image_tools cam2image --ros-args \
    -p burger_mode:=false \
    -p device_id:=0 \
    -p frequency:=5.0 \
    -p width:=320 \
    -p height:=240 \
    -p frame_id:=camera_color_optical_frame \
    -r image:=/camera/color/image_raw
}

check_actual_image_topics() {
  local frame_check_status frame_check_attempt
  if [[ "${STARTUP_SESSION_ACTIVE:-0}" == 1 ]]; then
    local -a requirements=()
    while (( $# )); do
      [[ "$1" == --topic && $# -ge 2 ]] || return 3
      requirements+=(--image "$2")
      shift 2
    done
    startup_session_query 4 "${requirements[@]}"
    return $?
  fi
  [[ -r "$SCRIPT_DIR/check_image_frames.py" ]] || {
    echo "[相机检查故障] 缺少只读图像核验程序。" >&2
    return 1
  }
  # The four-second receive window starts after Python imports and DDS node
  # construction. Allow bounded startup/shutdown overhead, especially while
  # MoveIt is loading; do not kill a healthy checker before it can report a
  # genuine missing-frame result. Frame age and receive window stay unchanged.
  for frame_check_attempt in 1 2; do
    if PYTHONNOUSERSITE=1 OPENBLAS_NUM_THREADS=1 timeout -k 2s 12s \
      /usr/bin/python3 "$SCRIPT_DIR/check_image_frames.py" --timeout 4 "$@"; then
      return 0
    else
      frame_check_status=$?
    fi
    # Restart only this disposable read-only checker after a process timeout.
    # A real missing-frame result (2) goes to the camera recovery policy;
    # other errors fail closed. Never restart cameras or claim fresh frames
    # merely because the checker timed out. Two attempts bound this repair.
    if [[ "$frame_check_status" == 124 || "$frame_check_status" == 137 ]] &&
      (( frame_check_attempt < 2 )); then
      echo "[相机检查恢复] CAMERA_CHECK_RETRY status=$frame_check_status；仅重启只读检查器，不重启相机或控制栈。" >&2
      sleep 1
      continue
    fi
    return "$frame_check_status"
  done
}

camera_has_required_frame() {
  # One typed subscriber checks both streams without CLI daemon/type inference
  # or formatting complete images. Status 2 means missing/invalid real frames;
  # other failures belong to the checker and must not trigger camera restarts.
  local -a topics=(--topic /camera/depth/image_raw)
  if [[ "$DEPTH_ONLY_TARGET" == "1" || "$DEPTH_ONLY_TARGET" == "true" ||
    "$DEPTH_ONLY_TARGET" == "yes" ]]; then
    check_actual_image_topics "${topics[@]}"
    return $?
  fi
  topics+=(--topic /camera/color/image_raw)
  check_actual_image_topics "${topics[@]}"
}

wait_for_actual_frame() {
  local topic="$1" label="$2" next_report=$((SECONDS + 10))
  local missing_frames=0 recovery_attempts=0 frame_check_status
  echo "[等待] 等待 ${label} 首帧；收到真实图像后才继续启动..."
  while true; do
    if check_actual_image_topics --topic "$topic"; then
      echo "[就绪] 已收到 ${label} 首帧。"
      return 0
    else
      frame_check_status=$?
      (( frame_check_status == 2 )) || fail "图像核验程序异常（返回码 $frame_check_status）；不据此重启相机。"
    fi
    ((missing_frames += 1))
    # The continuous guard starts only after both input streams are ready.
    # Recover a stale reused camera or blocked V4L2 child during startup too.
    if (( missing_frames >= 3 )) &&
      [[ "$topic" == /camera/depth/image_raw || "$topic" == /camera/color/image_raw ]]; then
      if (( recovery_attempts >= 3 )); then
        fail "${label} 三次输入恢复后仍无真实首帧；停止启动并保持机械臂使能。"
      fi
      ((recovery_attempts += 1))
      echo "[相机] ${label} 启动无帧，执行第 ${recovery_attempts}/3 次输入恢复。"
      if [[ "$topic" == /camera/depth/image_raw ]]; then
        stop_astra_camera
        sleep 2
        start_astra_camera
      else
        stop_rgb_camera
        sleep 2
        start_rgb_camera
      fi
      missing_frames=0
    fi
    if (( SECONDS >= next_report )); then
      echo "[等待] ${label} 尚未收到首帧；相机自动恢复仍在运行。"
      next_report=$((SECONDS + 10))
    fi
    sleep 1
  done
}

start_camera_health_guard() {
  local logfile="$LOG_DIR/camera_health.log"
  : > "$logfile"
  (
    # Runtime guard remains the original independent checker. It must not
    # depend on a startup-only observer that is deliberately stopped below.
    STARTUP_SESSION_ACTIVE=0
    STARTUP_SESSION_PID=""
    STARTUP_SESSION_STATE=""
    local missing_frames=0 restart_backoff_s=3 frame_check_status
    while true; do
      if camera_has_required_frame; then
        if (( restart_backoff_s > 3 )); then
          echo "[$(date '+%F %T')] CAMERA_FRAMES_RECOVERED"
        fi
        missing_frames=0
        restart_backoff_s=3
        sleep 5
        continue
      else
        frame_check_status=$?
        if (( frame_check_status != 2 )); then
          echo "[$(date '+%F %T')] CAMERA_MONITOR_FAILED status=$frame_check_status; no camera restart"
          exit 1
        fi
      fi

      ((missing_frames += 1))
      if (( missing_frames < 2 )); then
        sleep 5
        continue
      fi

      echo "[$(date '+%F %T')] CAMERA_NO_FRAMES: restarting RGB-D pipeline after ${restart_backoff_s}s"
      stop_rgb_camera
      stop_astra_camera
      sleep "$restart_backoff_s"
      start_astra_camera
      if [[ "$DEPTH_ONLY_TARGET" != "1" && "$DEPTH_ONLY_TARGET" != "true" &&
        "$DEPTH_ONLY_TARGET" != "yes" ]]; then
        start_rgb_camera
      fi
      missing_frames=0
      restart_backoff_s=$((restart_backoff_s * 2))
      if (( restart_backoff_s > 30 )); then
        restart_backoff_s=30
      fi
      sleep 5
    done
  ) >>"$logfile" 2>&1 &
  CAMERA_HEALTH_PID="$!"
  echo "[相机] 已启用无帧自动恢复；仅重启 RGB-D 输入，不影响机械臂控制栈。"
}

gs_usb_echo_error_count() {
  sudo -n dmesg --color=never 2>/dev/null |
    grep -Ec 'gs_usb .*Unexpected (out of range|unused) echo id' || true
}

can_echo_identity() {
  local boot index device usb_epoch
  boot=$(</proc/sys/kernel/random/boot_id)
  index=$(</sys/class/net/can0/ifindex)
  device=$(readlink -f /sys/class/net/can0/device) || return 1
  [[ -n "$boot" && "$index" =~ ^[0-9]+$ && -n "$device" ]] || return 1
  usb_epoch=$(<"${device%/*}/devnum") || return 1
  [[ "$usb_epoch" =~ ^[0-9]+$ ]] || return 1
  printf '%s:%s:%s:%s\n' "$boot" "$index" "$usb_epoch" "$device"
}

gs_usb_echo_error_snapshot() {
  local messages errors count digest
  messages=$(sudo -n dmesg --color=never) || return 1
  errors=$(grep -E 'gs_usb .*Unexpected (out of range|unused) echo id' <<<"$messages" || true)
  count=0
  if [[ -n "$errors" ]]; then count=$(printf '%s\n' "$errors" | wc -l); fi
  digest=$(printf '%s' "$errors" | sha256sum)
  printf '%s %s\n' "$count" "${digest%% *}"
}

recover_unhandled_gs_usb_echo_error() {
  # Check history, never bounce a link on cumulative boot-wide log counts.
  local root="${XDG_STATE_HOME:-$HOME/.local/state}/brain_robot"
  local marker="$root/can0_echo.state" identity snapshot count digest
  local schema saved_identity saved_count saved_digest extra
  identity=$(can_echo_identity) || fail "无法确认 can0 启动/接口身份；不自动重建。"
  snapshot=$(gs_usb_echo_error_snapshot) || fail "无法读取 CAN 内核异常；不把未知当作零异常。"
  read -r count digest <<<"$snapshot"
  [[ "$count" =~ ^[0-9]+$ && "$digest" =~ ^[a-f0-9]{64}$ ]] || fail "CAN 异常快照无效。"
  if [[ -e "$marker" ]]; then
    read -r schema saved_identity saved_count saved_digest extra < "$marker" || fail "CAN 异常状态记录不可读。"
    [[ "$schema" == v1 && -n "$saved_identity" && "$saved_count" =~ ^[0-9]+$ &&
       "$saved_digest" =~ ^[a-f0-9]{64}$ && -z "$extra" ]] || fail "CAN 异常状态记录损坏；保留原件，不自动重建。"
    if [[ "$identity" == "$saved_identity" &&
      ( "$count" != "$saved_count" || "$digest" != "$saved_digest" ) ]]; then
      CAN_STARTUP_RECOVERY_REQUIRED=1
      echo "[CAN] 同一连接出现新异常或日志覆盖；启动前执行一次有界恢复，不直接进入运动。"
    fi
  fi
  CAN_ECHO_BASELINE_COUNT="$count"
  CAN_ECHO_BASELINE_RECORD="v1 $identity $count $digest"
  printf '%s\n' "$CAN_ECHO_BASELINE_RECORD" > "$LOG_DIR/can0_echo.baseline"
  echo "[CAN] 历史 echo 异常 $count 条仅作基线；不据历史记录重建接口。"
}

record_verified_can_echo_baseline() {
  local root="${XDG_STATE_HOME:-$HOME/.local/state}/brain_robot" identity snapshot marker temporary
  local count digest
  identity=$(can_echo_identity) || fail "CAN 接口身份读取失败；不保存已验证状态。"
  snapshot=$(gs_usb_echo_error_snapshot) || fail "CAN 异常快照读取失败；不保存已验证状态。"
  read -r count digest <<<"$snapshot"
  [[ "v1 $identity $count $digest" == "${CAN_ECHO_BASELINE_RECORD:-}" ]] ||
    fail "CAN 启动期间接口身份或异常记录变化；拒绝继续，不自动重建。"
  mkdir -p -- "$root" || fail "无法创建 CAN 状态目录。"
  marker="$root/can0_echo.state"
  temporary=$(mktemp "$root/.can0_echo.XXXXXX") || fail "无法暂存 CAN 状态。"
  printf '%s\n' "$CAN_ECHO_BASELINE_RECORD" > "$temporary"
  mv -- "$temporary" "$marker" || fail "无法保存 CAN 状态。"
}

start_can_interface_once() {
  local error_log="$LOG_DIR/can0_start_error.log" result
  if timeout -k 2s 5s sudo -n ip link set can0 up >"$error_log" 2>&1; then return 0; else result=$?; fi
  echo "[CAN] can0 启动失败（返回码 $result）；交由启动前有界恢复处理。" >&2
  sed -n '1,8p' "$error_log" >&2
  ip -details -statistics link show can0 >>"$error_log" 2>&1 || true
  return "$result"
}

can_recovery_target_matches() {
  # Pin this installation's exact adapter. Never reset a hub, camera or an
  # arbitrary can0. Revalidate before every link/driver mutation.
  local device="${CAN_RECOVERY_DEVICE:-}" interface="${CAN_RECOVERY_INTERFACE:-}" actual
  [[ -n "$device" && -n "$interface" && -d "$device/$interface" ]] || return 1
  [[ "$(<"$device/idVendor")" == 1d50 && "$(<"$device/idProduct")" == 606f &&
     "$(<"$device/serial")" == 003F001E5246570520323934 &&
     "$(<"$device/$interface/bInterfaceNumber")" == 00 ]] || return 1
  if [[ -e /sys/class/net/can0 ]]; then
    actual=$(readlink -f /sys/class/net/can0/device) || return 1
    [[ "$actual" == "$device/$interface" ]] || return 1
  fi
  if [[ -L "$device/$interface/driver" ]]; then
    actual=$(readlink -f "$device/$interface/driver") || return 1
    [[ "$actual" == /sys/bus/usb/drivers/gs_usb ]] || return 1
  fi
}

find_can_recovery_target() {
  local candidate device found=0
  CAN_RECOVERY_DEVICE=""
  CAN_RECOVERY_INTERFACE=""
  for candidate in /sys/bus/usb/devices/*; do
    [[ -r "$candidate/idVendor" && -r "$candidate/idProduct" && -r "$candidate/serial" ]] || continue
    [[ "$(<"$candidate/idVendor")" == 1d50 && "$(<"$candidate/idProduct")" == 606f &&
       "$(<"$candidate/serial")" == 003F001E5246570520323934 ]] || continue
    device=$(readlink -f "$candidate") || return 1
    CAN_RECOVERY_DEVICE="$device"
    CAN_RECOVERY_INTERFACE="${candidate##*/}:1.0"
    ((found += 1))
  done
  [[ "$found" == 1 ]] && can_recovery_target_matches
}

can_feedback_continuous() {
  local rx_path=/sys/class/net/can0/statistics/rx_packets previous current identity index
  [[ -r "$rx_path" ]] || return 1
  identity=$(can_echo_identity) || return 1
  previous=$(<"$rx_path")
  [[ "$previous" =~ ^[0-9]+$ ]] || return 1
  for index in 1 2 3; do
    sleep 1
    [[ -r "$rx_path" && "$(can_echo_identity)" == "$identity" ]] || return 1
    current=$(<"$rx_path")
    [[ "$current" =~ ^[0-9]+$ ]] && (( current > previous )) || return 1
    printf 'RX_CONTINUOUS interval=%s delta=%s identity=%s\n' \
      "$index" "$((current - previous))" "$identity" >> "$LOG_DIR/can_recovery.log"
    previous="$current"
  done
}

configure_can_link_once() {
  can_recovery_target_matches || return 1
  # Always down before changing bit timing. Interface recreation is awaited
  # separately, and never assumes the old ifindex survived a driver rebind.
  timeout -k 2s 5s sudo -n ip link set can0 down || return 1
  can_recovery_target_matches || return 1
  timeout -k 2s 5s sudo -n ip link set can0 type can bitrate 1000000 sample-point 0.75 || return 1
  configure_can_tx_queue
  start_can_interface_once || return 1
  local details
  details=$(ip -details link show can0) || return 1
  grep -Eq 'state (UP|UNKNOWN)' <<<"$details" &&
    grep -Fq 'bitrate 1000000' <<<"$details" &&
    grep -Fq 'sample-point 0.750' <<<"$details"
}

accept_can_recovery_feedback() {
  # Establish the post-reconfiguration epoch BEFORE watching RX, so new
  # kernel errors during acceptance cannot be saved as historical noise.
  recover_unhandled_gs_usb_echo_error
  can_feedback_continuous || return 1
  record_verified_can_echo_baseline
}

can_resume_enabled() {
  [[ "$CAN_RESUME_MAX" == unlimited ]] || (( CAN_RESUME_MAX > 0 ))
}

can_resume_budget_available() {
  [[ "$CAN_RESUME_MAX" == unlimited ]] || (( RUNTIME_ATTEMPT < CAN_RESUME_MAX ))
}

can_recovery_wait_allowed() {
  [[ "${RUNTIME_CANCELLED:-0}" == 0 ]] || return 1
  local veto="${BRAIN_ROBOT_FROZEN_RESUME_VETO:-/nonexistent}"
  [[ ! -e "$veto" && ! -L "$veto" ]] || return 1
  if [[ -n "${RUNTIME_STOP_OBSERVER_PID:-}" ]]; then
    kill -0 "$RUNTIME_STOP_OBSERVER_PID" 2>/dev/null || return 1
  fi
  if [[ -n "${LOG_DIR:-}" ]] &&
    grep -Fxq -e USER_SIGNAL -e EXTERNAL_STOP "$LOG_DIR/runtime_recovery.journal" 2>/dev/null; then
    return 1
  fi
  return 0
}

stop_can_recovery_worker() {
  if [[ -n "${CAN_RECOVERY_PID:-}" ]]; then
    kill -TERM "$CAN_RECOVERY_PID" 2>/dev/null || true
    wait "$CAN_RECOVERY_PID" 2>/dev/null || true
    CAN_RECOVERY_PID=""
  fi
}

recover_can_before_motion_once() {
  local deadline interface_path driver
  [[ "${MOTION_ARMED:-0}" == 0 ]] || fail "运动输出尚未停止；拒绝恢复 CAN。"
  visual_stack_processes_exist && fail "控制栈仍在运行；拒绝重连 CAN。"
  if pgrep -f '/piper_single_ctrl([[:space:]]|$)' >/dev/null 2>&1; then
    fail "PiPER 驱动仍在运行；拒绝重连 CAN。"
  fi
  find_can_recovery_target || fail "无法唯一确认原 USB-CAN（序列号 003F001E5246570520323934）；请检查 VMware 透传。不操作其他 USB 设备。"
  echo "[CAN恢复] 仅恢复原 USB-CAN，不发送使能、模式、关节或夹爪命令。"
  printf 'RECOVERY_BEGIN device=%s interface=%s\n' "$CAN_RECOVERY_DEVICE" \
    "$CAN_RECOVERY_INTERFACE" >> "$LOG_DIR/can_recovery.log"
  if ip link show can0 >/dev/null 2>&1; then
    echo "[CAN恢复] 1/2：重启 can0 并恢复 1 Mbps/0.75，检查连续接收。"
    if configure_can_link_once >> "$LOG_DIR/can_recovery.log" 2>&1 && accept_can_recovery_feedback; then
      echo "[CAN恢复] 接口恢复通过。"
      return 0
    fi
  fi
  echo "[CAN恢复] 2/2：仅重绑已核对序列号的 gs_usb 接口，最多一次。"
  can_recovery_target_matches || fail "恢复期间 USB-CAN 身份变化；停止，不重绑。"
  interface_path="$CAN_RECOVERY_DEVICE/$CAN_RECOVERY_INTERFACE"
  if [[ -L "$interface_path/driver" ]]; then
    driver=$(readlink -f "$interface_path/driver")
    [[ "$driver" == /sys/bus/usb/drivers/gs_usb ]] || fail "USB-CAN 驱动不符；停止恢复。"
    printf '%s' "$CAN_RECOVERY_INTERFACE" | timeout -k 2s 5s sudo -n tee \
      /sys/bus/usb/drivers/gs_usb/unbind >> "$LOG_DIR/can_recovery.log" 2>&1 ||
      fail "本次 USB-CAN 驱动解绑失败。"
  fi
  can_recovery_target_matches || fail "USB-CAN 已消失或身份变化；停止恢复。"
  printf '%s' "$CAN_RECOVERY_INTERFACE" | timeout -k 2s 5s sudo -n tee \
    /sys/bus/usb/drivers/gs_usb/bind >> "$LOG_DIR/can_recovery.log" 2>&1 ||
    fail "USB-CAN 驱动重绑失败；请在 VMware 重新连接适配器。"
  deadline=$((SECONDS + 8))
  while (( SECONDS < deadline )); do
    ip link show can0 >/dev/null 2>&1 && break
    sleep 1
  done
  if ip link show can0 >/dev/null 2>&1 &&
    configure_can_link_once >> "$LOG_DIR/can_recovery.log" 2>&1 && accept_can_recovery_feedback; then
    echo "[CAN恢复] 驱动重绑后连续接收通过。"
    return 0
  fi
  fail "CAN 自动恢复未成功，未启动抓取。请在 VMware 重连 USB-CAN；若仍无反馈，电脑侧拔插 USB。详情：$LOG_DIR/can_recovery.log"
}

recover_can_before_motion() {
  local cycle=0 backoff=1 remaining result schema identity count digest extra
  [[ "${MOTION_ARMED:-0}" == 0 && "${CAN_STARTUP_RECOVERY_ATTEMPTED:-0}" == 0 ]] ||
    fail "CAN 恢复必须在旧输出停止后、启动运动前进行。"
  visual_stack_processes_exist && fail "控制栈仍在运行；拒绝重连 CAN。"
  if pgrep -f '/piper_single_ctrl([[:space:]]|$)' >/dev/null 2>&1; then
    fail "PiPER 驱动仍在运行；拒绝重连 CAN。"
  fi
  CAN_STARTUP_RECOVERY_ATTEMPTED=1
  while true; do
    can_recovery_wait_allowed || fail "恢复等待已取消或停止观察器不可用；不自动续跑。"
    ((cycle += 1))
    printf 'RECOVERY_CYCLE_BEGIN cycle=%s\n' "$cycle" >> "$LOG_DIR/can_recovery.log"
    # The existing bounded sequence uses fail/exit internally. Isolate only
    # that sequence, never the robot stack; its failure must not kill the task.
    (
      trap - EXIT
      trap 'exit 130' INT TERM USR1
      recover_can_before_motion_once
    ) &
    CAN_RECOVERY_PID=$!
    while kill -0 "$CAN_RECOVERY_PID" 2>/dev/null; do
      if ! can_recovery_wait_allowed; then
        stop_can_recovery_worker
        fail "恢复等待已取消或停止观察器不可用；不自动续跑。"
      fi
      sleep .2
    done
    if wait "$CAN_RECOVERY_PID"; then result=0; else result=$?; fi
    CAN_RECOVERY_PID=""
    can_recovery_wait_allowed || fail "恢复完成前已取消；不自动续跑。"
    if (( result == 0 )); then
      # Carry the child's verified epoch back without inventing a new baseline.
      read -r schema identity count digest extra < "$LOG_DIR/can0_echo.baseline" ||
        fail "恢复后的 CAN 基线不可读；不自动续跑。"
      [[ "$schema" == v1 && -n "$identity" && "$count" =~ ^[0-9]+$ &&
         "$digest" =~ ^[a-f0-9]{64}$ && -z "$extra" ]] || fail "恢复后的 CAN 基线无效。"
      CAN_ECHO_BASELINE_COUNT="$count"
      CAN_ECHO_BASELINE_RECORD="v1 $identity $count $digest"
      record_verified_can_echo_baseline
      printf 'RECOVERY_CYCLE_ACCEPTED cycle=%s\n' "$cycle" >> "$LOG_DIR/can_recovery.log"
      return 0
    fi
    (( result == 1 )) || fail "CAN 恢复程序异常退出（$result）；不自动重试未知故障。"
    can_resume_enabled || fail "本次有界 CAN 恢复失败，自动重试已关闭。"
    printf 'RECOVERY_CYCLE_FAILED cycle=%s status=%s backoff_s=%s\n' \
      "$cycle" "$result" "$backoff" >> "$LOG_DIR/can_recovery.log"
    echo "[CAN等待] 第 $cycle 次有界恢复未通过；保留任务，${backoff} 秒后重试。可随时取消。"
    remaining=$((backoff * 5))
    while (( remaining > 0 )); do
      can_recovery_wait_allowed || fail "恢复等待已取消或停止观察器不可用；不自动续跑。"
      sleep .2
      ((remaining -= 1)) || true
    done
    backoff=$((backoff * 2))
    if (( backoff > 30 )); then backoff=30; fi
  done
}

can_stop_acknowledged() {
  [[ -n "${LOG_DIR:-}" ]] &&
    grep -Fxq -e CAN_FAULT_STOP -e SOFTWARE_STOP "$LOG_DIR/runtime_recovery.journal" 2>/dev/null
}

stop_owned_can_stop_publisher() {
  if [[ -n "${CAN_STOP_PUBLISHER_PID:-}" ]]; then
    # GNU timeout forwards TERM to its owned process group; reap it before
    # allowing another attempt, so no old stop publisher reaches a new worker.
    kill -TERM "$CAN_STOP_PUBLISHER_PID" 2>/dev/null || true
    wait "$CAN_STOP_PUBLISHER_PID" 2>/dev/null || true
    CAN_STOP_PUBLISHER_PID=""
  fi
}

notify_can_fault_stop_and_wait_for_ack() {
  local deadline=$((SECONDS + 8)) acknowledged=1
  # Volatile repeated stop-only delivery tolerates delayed DDS discovery. A
  # matching subscriber or CLI exit status is NOT an executor acknowledgement.
  timeout -k 1s 9s ros2 topic pub --rate 10 --wait-matching-subscriptions 1 \
    --qos-durability volatile --qos-reliability reliable \
    /brain_robot_control/can_fault_stop std_msgs/msg/Bool '{data: true}' \
    >>"$LOG_DIR/can_stop_delivery.log" 2>&1 &
  CAN_STOP_PUBLISHER_PID=$!
  while (( SECONDS < deadline )); do
    if can_stop_acknowledged; then acknowledged=0; break; fi
    kill -0 "$CAN_STOP_PUBLISHER_PID" 2>/dev/null || break
    sleep .1
  done
  stop_owned_can_stop_publisher
  if (( acknowledged == 0 )); then
    echo "CAN_STOP_ACKNOWLEDGED: executor receipt observed; publisher reaped"
  else
    echo "CAN_STOP_NOT_ACKNOWLEDGED: stop anyway; automatic resume remains forbidden"
  fi
  return "$acknowledged"
}

wait_for_can_stop_delivery() {
  [[ "${CAN_AUTO_RESUME:-0}" == 1 && "${P4_OPEN_LOOP:-0}" == 0 &&
     "${DEPTH_ONLY_TARGET:-0}" == 0 && "${STOP_AFTER_TARGET_ACQUIRED:-0}" == 0 ]] || return 0
  (( ${MOTION_ARMED:-0} && ! ${SUCCESSFUL_CYCLE_COMPLETE:-0} )) && can_resume_enabled || return 0
  [[ -n "${CAN_HEALTH_PID:-}" ]] || return 0
  local deadline=$((SECONDS + 12)) rx_path=/sys/class/net/can0/statistics/rx_packets
  local previous_rx="" current_rx=""
  [[ ! -r "$rx_path" ]] || previous_rx=$(<"$rx_path")
  while (( SECONDS < deadline )); do
    # Operator/external stop must not wait for a recoverable-CAN handshake.
    if grep -Fxq -e USER_SIGNAL -e EXTERNAL_STOP "$LOG_DIR/runtime_recovery.journal" 2>/dev/null ||
       [[ -e "${BRAIN_ROBOT_FROZEN_RESUME_VETO:-/nonexistent}" ]]; then return 0; fi
    if can_stop_acknowledged; then
      # The executor can append its receipt before the guard observes it and
      # reaps the stop-only publisher. Do not tear down that in-flight guard
      # in this interval. With no guard stop in flight, preserve prompt cleanup.
      if ! grep -Eq ' (CAN_RX_STALLED_3S|CAN_INTERFACE_LOST|GS_USB_ECHO_ID_ERROR):' \
          "$LOG_DIR/can_health.log" 2>/dev/null ||
         grep -Eq '^CAN_STOP_(ACKNOWLEDGED|NOT_ACKNOWLEDGED):' \
          "$LOG_DIR/can_health.log" 2>/dev/null; then
        return 0
      fi
    fi
    kill -0 "$CAN_HEALTH_PID" 2>/dev/null || return 0
    sleep .1
    if [[ -r "$rx_path" ]]; then
      current_rx=$(<"$rx_path")
      if [[ "$previous_rx" =~ ^[0-9]+$ && "$current_rx" =~ ^[0-9]+$ ]] &&
         (( current_rx > previous_rx )) &&
         ! grep -Eq ' (CAN_RX_STALLED_3S|CAN_INTERFACE_LOST|GS_USB_ECHO_ID_ERROR):' "$LOG_DIR/can_health.log" 2>/dev/null; then
        return 0  # No CAN stop in flight: do not delay unrelated fault cleanup.
      fi
      previous_rx=$current_rx
    fi
  done
}

start_can_health_guard() {
  local parent_pid=$BASHPID logfile="$LOG_DIR/can_health.log"
  : > "$logfile"
  (
    CAN_STOP_PUBLISHER_PID=""
    trap 'stop_owned_can_stop_publisher' EXIT
    trap 'exit 0' INT TERM
    local rx_path=/sys/class/net/can0/statistics/rx_packets
    local last_rx current_rx stagnant=0 baseline loop=0 echoes reason
    baseline="${CAN_ECHO_BASELINE_COUNT:-}"
    if [[ ! "$baseline" =~ ^[0-9]+$ ]]; then baseline=$(gs_usb_echo_error_count); fi
    [[ "$baseline" =~ ^[0-9]+$ ]] || baseline=0
    [[ -r "$rx_path" ]] && last_rx=$(<"$rx_path") || last_rx=0
    while sleep 1; do
      reason=""
      if ! ip link show can0 >/dev/null 2>&1 || [[ ! -r "$rx_path" ]]; then
        reason="CAN_INTERFACE_LOST"
      else
        current_rx=$(<"$rx_path")
        if (( current_rx > last_rx )); then
          stagnant=0
        else
          ((stagnant += 1))
        fi
        last_rx=$current_rx
        if (( stagnant >= 3 )); then
          reason="CAN_RX_STALLED_3S"
        fi
      fi

      ((loop += 1))
      if (( loop % 5 == 0 )); then
        echoes=$(gs_usb_echo_error_count)
        [[ "$echoes" =~ ^[0-9]+$ ]] || echoes=$baseline
        if (( echoes > baseline )); then
          reason="GS_USB_ECHO_ID_ERROR"
        fi
      fi

      if [[ -z "$reason" ]] && ! center_process_healthy; then
        reason="REQUIRED_CONTROL_PROCESS_EXITED"
      fi
      if [[ -n "$reason" ]]; then
        echo "[$(date '+%F %T')] $reason: stop outputs and preserve enable"
        if [[ "$reason" == REQUIRED_CONTROL_PROCESS_EXITED ]]; then
          timeout -k 2s 3s ros2 topic pub --once /brain_robot_control/emergency_stop \
            std_msgs/msg/Bool '{data: true}' >/dev/null 2>&1 || true
          kill -TERM "$parent_pid" 2>/dev/null || true
        else
          notify_can_fault_stop_and_wait_for_ack || true
          kill -USR1 "$parent_pid" 2>/dev/null || true
        fi
        exit 0
      fi
    done
  ) >>"$logfile" 2>&1 &
  CAN_HEALTH_PID=$!
  echo "[CAN] 已启用运行期守护：3 秒 RX 停滞或新 gs_usb echo 异常将停止输出并保持使能。"
}

configure_can_tx_queue() {
  local can_tx_queue="${BRAIN_ROBOT_CAN_TX_QUEUE:-1000}" can_details
  can_details=$(ip -details link show can0 2>/dev/null || true)
  if grep -Fq "qlen ${can_tx_queue}" <<<"$can_details"; then
    return 0
  fi
  timeout -k 2s 5s sudo -n ip link set can0 txqueuelen "$can_tx_queue" ||
    fail "无法将 can0 TX 队列设置为 ${can_tx_queue}；拒绝进入运动流程。"
  echo "[CAN] 已将 can0 TX 队列设置为 ${can_tx_queue}，避免反馈高峰时发送队列溢出。"
}

configure_can() {
  local can_details attempt
  CAN_STARTUP_RECOVERY_REQUIRED=0
  CAN_STARTUP_RECOVERY_ATTEMPTED=0
  : > "$LOG_DIR/can_recovery.log"
  command -v ip >/dev/null 2>&1 || fail "未找到 ip 命令。"
  if ! ip link show can0 >/dev/null 2>&1; then
    echo "[CAN] 未找到 can0，尝试加载 gs_usb..."
    timeout -k 2s 5s sudo -n modprobe gs_usb || fail "无法加载 gs_usb 驱动。"
    for attempt in {1..5}; do
      ip link show can0 >/dev/null 2>&1 && break
      sleep 1
    done
  fi
  if ip link show can0 >/dev/null 2>&1; then
    recover_unhandled_gs_usb_echo_error
    can_details=$(ip -details link show can0)
    if [[ "$CAN_STARTUP_RECOVERY_REQUIRED" == 0 ]] &&
      grep -Eq 'state (UP|UNKNOWN)' <<<"$can_details" &&
      grep -Fq 'bitrate 1000000' <<<"$can_details" &&
      grep -Fq 'sample-point 0.750' <<<"$can_details"; then
      configure_can_tx_queue
      if can_feedback_continuous; then
        record_verified_can_echo_baseline
        echo "[CAN] 复用 1 Mbps/0.75 can0，已验证连续 3 秒 RX 增长。"
        return 0
      fi
    fi
  fi
  recover_can_before_motion
}

node_exists() {
  timeout -k 2s 5s ros2 node list 2>/dev/null | grep -Fxq "$1"
}

visual_stack_processes_exist() {
  # Use process identities rather than `ros2 node list`: DDS discovery can
  # retain nodes from a just-terminated launch for longer than this script's
  # startup window. Match executable paths, not service-client arguments.
  pgrep -f \
    'ros2 launch brain_robot_ball_pick cube_visual_search\.launch\.py|/brain_robot_pick_place/(piper_jog_adapter\.py|measured_joint_state_relay|visual_search_controller|grasp_lift_executor|active_scan_supervisor|pointcloud_tf_gate|depth_cube_probe\.py)([[:space:]]|$)|/moveit_servo/servo_node_main([[:space:]]|$)|/moveit_ros_move_group/move_group([[:space:]]|$)|/robot_state_publisher/robot_state_publisher.*piper_moveit_joint_states|/tf2_ros/static_transform_publisher.*piper_camera_mount_tf' \
    >/dev/null 2>&1
}

stop_stale_visual_stack() {
  if ! visual_stack_processes_exist; then
    return 0
  fi

  echo "[清理] 检测到上一轮遗留的 MoveIt/Servo/视觉控制栈，正在停止..."
  timeout -k 2s 5s ros2 service call /visual_search_controller/stop \
    std_srvs/srv/Trigger '{}' >/dev/null 2>&1 || true
  timeout -k 2s 5s ros2 service call /servo_node/stop_servo \
    std_srvs/srv/Trigger '{}' >/dev/null 2>&1 || true

  # A terminated ros2 launch normally stops every child. The following
  # process-specific fallbacks handle a launch parent that was interrupted
  # before it could forward SIGINT to its children.
  pkill -TERM -f 'ros2 launch brain_robot_ball_pick cube_visual_search.launch.py' \
    2>/dev/null || true
  sleep 2
  if visual_stack_processes_exist; then
    pkill -TERM -f '/brain_robot_pick_place/(piper_jog_adapter.py|measured_joint_state_relay|visual_search_controller|grasp_lift_executor|active_scan_supervisor|pointcloud_tf_gate|depth_cube_probe.py)' \
      2>/dev/null || true
    pkill -TERM -f '/moveit_servo/servo_node_main' 2>/dev/null || true
    pkill -TERM -f '/moveit_ros_move_group/move_group' 2>/dev/null || true
    pkill -TERM -f '/robot_state_publisher/robot_state_publisher.*piper_moveit_joint_states' \
      2>/dev/null || true
    pkill -TERM -f '/tf2_ros/static_transform_publisher.*piper_camera_mount_tf' \
      2>/dev/null || true
  fi

  local deadline=$((SECONDS + 15))
  while (( SECONDS < deadline )); do
    if ! visual_stack_processes_exist; then
      echo "[清理] 旧控制栈已退出。"
      return 0
    fi
    sleep 1
  done
  fail "旧 MoveIt/Servo/视觉控制栈未完全退出；拒绝启动第二套控制器。"
}

stop_stale_low_level_stack() {
  local pattern="$1" label="$2" deadline pid pgid
  if ! pgrep -f "$pattern" >/dev/null 2>&1; then
    return 0
  fi

  echo "[清理] 检测到遗留的 ${label}，正在停止..."
  while read -r pid; do
    [[ "$pid" =~ ^[0-9]+$ ]] || continue
    pgid=$(ps -o pgid= -p "$pid" 2>/dev/null | tr -d ' ')
    if [[ -n "$pgid" && "$pgid" == "$pid" ]]; then
      kill -TERM -- "-$pgid" 2>/dev/null || true
    else
      kill -TERM "$pid" 2>/dev/null || true
    fi
  done < <(pgrep -f "$pattern" || true)

  deadline=$((SECONDS + 15))
  while (( SECONDS < deadline )); do
    if ! pgrep -f "$pattern" >/dev/null 2>&1; then
      echo "[清理] 遗留的 ${label} 已退出。"
      return 0
    fi
    sleep 1
  done
  echo "[清理] ${label} 未响应 TERM，发送 KILL..."
  pkill -KILL -f "$pattern" 2>/dev/null || true
  sleep 1
  if pgrep -f "$pattern" >/dev/null 2>&1; then
    fail "遗留的 ${label} 未完全退出；拒绝启动第二套控制器。"
  fi
  return 0
}

topic_exists() {
  timeout -k 2s 5s ros2 topic list 2>/dev/null | grep -Fxq "$1"
}

stop_motion_handshake_worker() {
  if [[ -n "${MOTION_HANDSHAKE_PID:-}" ]]; then
    kill -TERM "$MOTION_HANDSHAKE_PID" 2>/dev/null || true
    wait "$MOTION_HANDSHAKE_PID" 2>/dev/null || true
    MOTION_HANDSHAKE_PID=""
  fi
}

enable_physical_motion() {
  center_process_healthy || return 1
  if [[ -n "${RUNTIME_SUPERVISOR_DIR:-}" && -f "$RUNTIME_SUPERVISOR_DIR/external_stop.json" ]]; then
    echo "[停止] 已锁存外部停止；拒绝使能或重新放行输出。" >&2
    return 1
  fi
  [[ -r "$MOTION_HANDSHAKE_HELPER" ]] || { echo "[错误] 缺少运动应答核验程序。" >&2; return 1; }
  local result enable_status=0 reply_dir reply_token
  reply_dir=$(mktemp -d "$LOG_DIR/motion_handshake.XXXXXX") || return 1
  reply_token="${reply_dir##*/}-$BASHPID"
  result=$(timeout -k 2s 8s ros2 service call /enable_srv piper_msgs/srv/Enable \
    '{enable_request: true}' 2>&1) || enable_status=$?
  printf 'exit_code=%s\n%s\n' "$enable_status" "$result" > "$reply_dir/enable_cli.log"
  if ! grep -Eq 'enable_response=True' <<<"$result"; then
    # The arm may already be physically enabled.  The driver can return
    # false for a repeated enable request; that must not prevent key 1 from
    # attempting the reset path.
    echo "[警告] PiPER 重复使能未返回 True；继续尝试运动门和适配器。"
  fi
  # Reuse one typed client; retain its terminal reply BEFORE DDS teardown.
  # Never infer success from adapter logs or a timed-out CLI's text output.
  timeout -k 2s 40s env PYTHONNOUSERSITE=1 /usr/bin/python3 "$MOTION_HANDSHAKE_HELPER" run \
    --report "$reply_dir/result.json" --token "$reply_token" \
    --veto "${RUNTIME_SUPERVISOR_DIR:-$reply_dir}/external_stop.json" \
    > "$reply_dir/client.log" 2>&1 &
  MOTION_HANDSHAKE_PID=$!
  while [[ ! -f "$reply_dir/result.json" ]] && kill -0 "$MOTION_HANDSHAKE_PID" 2>/dev/null; do
    if ! center_process_healthy ||
      [[ -e "${RUNTIME_SUPERVISOR_DIR:-$reply_dir}/external_stop.json" ]]; then
      stop_motion_handshake_worker
      return 1
    fi
    sleep .05
  done
  # A completed response is authoritative even if client shutdown needs TERM.
  # Reap this owned client before permitting the first trajectory.
  stop_motion_handshake_worker
  if center_process_healthy &&
    [[ ! -e "${RUNTIME_SUPERVISOR_DIR:-$reply_dir}/external_stop.json" ]] &&
    PYTHONNOUSERSITE=1 /usr/bin/python3 "$MOTION_HANDSHAKE_HELPER" validate \
      --report "$reply_dir/result.json" --token "$reply_token"; then
    MOTION_ARMED=1
    echo "[放行] 本次运动门和 arm 正式应答均已确认；日志：$reply_dir"
    return 0
  fi
  echo "[错误] 运动门/arm 未取得本次有效应答；不启动轨迹。详情：$reply_dir" >&2
  return 1
}

stop_trigger_reply_worker() {
  if [[ -n "${TRIGGER_REPLY_PID:-}" ]]; then
    local deadline=$((SECONDS + 2))
    kill -TERM "$TRIGGER_REPLY_PID" 2>/dev/null || true
    while kill -0 "$TRIGGER_REPLY_PID" 2>/dev/null && (( SECONDS < deadline )); do sleep .05; done
    # Only this owned DDS caller is disposable; never the server or arm driver.
    if kill -0 "$TRIGGER_REPLY_PID" 2>/dev/null; then kill -KILL "$TRIGGER_REPLY_PID" 2>/dev/null || true; fi
    wait "$TRIGGER_REPLY_PID" 2>/dev/null || true
    TRIGGER_REPLY_PID=""
  fi
}

request_trigger_reply() {
  local service="$1" reply_dir reply_token veto
  center_process_healthy || return 1
  [[ -r "$TRIGGER_REPLY_HELPER" ]] || { echo "[错误] 缺少正式服务应答核验程序。" >&2; return 1; }
  reply_dir=$(mktemp -d "$LOG_DIR/trigger_reply.XXXXXX") || return 1
  reply_token="${reply_dir##*/}-$BASHPID"
  veto="${RUNTIME_SUPERVISOR_DIR:-$reply_dir}/external_stop.json"
  [[ ! -e "$veto" && ! -L "$veto" ]] || return 1
  setsid env PYTHONNOUSERSITE=1 /usr/bin/python3 "$TRIGGER_REPLY_HELPER" run \
    --service "$service" --report "$reply_dir/result.json" --token "$reply_token" \
    --veto "$veto" > "$reply_dir/client.log" 2>&1 &
  TRIGGER_REPLY_PID=$!
  # Same single Future until a formal response or the original stop/health
  # supervision intervenes. No repeated start, no task deadline from CLI exit.
  while [[ ! -f "$reply_dir/result.json" ]] && kill -0 "$TRIGGER_REPLY_PID" 2>/dev/null; do
    if ! center_process_healthy || [[ -e "$veto" || -L "$veto" ]]; then
      stop_trigger_reply_worker
      return 1
    fi
    sleep .05
  done
  stop_trigger_reply_worker
  if center_process_healthy && [[ ! -e "$veto" && ! -L "$veto" ]] &&
    PYTHONNOUSERSITE=1 /usr/bin/python3 "$TRIGGER_REPLY_HELPER" validate \
      --service "$service" --report "$reply_dir/result.json" --token "$reply_token"; then
    echo "[应答] 已取得本次正式服务成功应答；调用进程退出不代表动作完成。日志：$reply_dir"
    return 0
  fi
  echo "[错误] 本次服务没有有效成功应答；不重发未知结果的请求。详情：$reply_dir" >&2
  return 1
}

start_visual_sequence() {
  echo "[启动] 从当前反馈姿态移动到观测姿态..."
  if ! request_trigger_reply /visual_search_controller/start; then
    echo "[错误] 视觉启动未取得本次正式确认；不能据此认定机械臂未启动。" >&2
    return 1
  fi
  local deadline=$((SECONDS + ${BRAIN_ROBOT_PREPARE_WAIT_SECONDS:-320})) status reason
  while (( SECONDS < deadline )); do
    # Start was acknowledged after the controller set PREPARE. Its depth-one
    # reason latch can replace OBSERVE_POSE_REACHED with TARGET_ACQUIRED before
    # this subscriber connects. Read the controller state, not a transient reason;
    # only its explicit post-PREPARE states establish observation completion.
    status=$(timeout -k 2s 4s ros2 topic echo --once \
      --qos-reliability reliable \
      --qos-durability transient_local \
      /brain_robot_visual_control/state 2>&1) || status=""
    if grep -Eq "^[[:space:]]*data: ['\"]?(SEARCH|LAST_PATH_REACQUIRE|LOCAL_SEARCH|ALIGN|NEAR_ALIGN_REFRAME|LEVEL_ALIGN|LEVEL_RECOVERY|FINAL_ALIGN|ALIGN_COMPLETE|GRASP_READY)['\"]?[[:space:]]*$" <<<"$status"; then
      if [[ "${P4_OPEN_LOOP:-0}" == "1" ]]; then
        echo "[P4] 观测姿态已达到，按该模式在SEARCH前停止。"
      else
        echo "[启动] 观测流程已完成；当前控制器状态：${status//$'\n'/ }"
      fi
      return 0
    fi
    if grep -Eq "^[[:space:]]*data: ['\"]?(FAULT|STOPPED|IDLE)['\"]?[[:space:]]*$" <<<"$status"; then
      reason=$(timeout -k 2s 4s ros2 topic echo --once \
        --qos-reliability reliable --qos-durability transient_local \
        /brain_robot_visual_control/reason 2>&1) || reason="reason unavailable"
      echo "[错误] 观测流程已中止：${status//$'\n'/ }；${reason//$'\n'/ }" >&2
      return 1
    fi
    sleep 1
  done
  echo "[错误] 等待观测姿态完成超时；未进入深度方块搜索。" >&2
  return 1
}

wait_for_zero_reset() {
  local result status veto="${RUNTIME_SUPERVISOR_DIR:-$LOG_DIR}/external_stop.json"
  echo "[复位] 等待控制器确认实际到零；外层不另设短于执行器的整段期限。"
  # The controller owns the bounded execution and fresh actual-position
  # convergence check. The adapter advances checked path time only on valid
  # output; nominal trajectory duration is not wall-clock completion time.
  # Do not cancel a progressing reset with a second, shorter shell deadline.
  while true; do
    center_process_healthy || return 1
    [[ ! -e "$veto" && ! -L "$veto" ]] || return 1
    result=$(timeout -k 2s 3s ros2 topic echo --once \
      --qos-reliability reliable \
      --qos-durability transient_local \
      /brain_robot_visual_control/reason 2>&1) || result=""
    center_process_healthy || return 1
    [[ ! -e "$veto" && ! -L "$veto" ]] || return 1
    if grep -Eq "^[[:space:]]*data: ['\"]?RESET_COMPLETE['\"]?[[:space:]]*$" <<<"$result"; then
      echo "[复位] 六轴已到达软件零点。"
      return 0
    fi
    status=$(timeout -k 2s 3s ros2 topic echo --once \
      --qos-reliability reliable \
      --qos-durability transient_local \
      /brain_robot_visual_control/state 2>&1) || status=""
    center_process_healthy || return 1
    [[ ! -e "$veto" && ! -L "$veto" ]] || return 1
    if grep -Eq "^[[:space:]]*data: ['\"]?FAULT['\"]?[[:space:]]*$" <<<"$status"; then
      echo "[复位] 控制器报告回位故障：${result//$'\n'/ }；不重发回零或失能。" >&2
      return 1
    fi
    if grep -Eq "^[[:space:]]*data: ['\"]?(STOPPED|IDLE)['\"]?[[:space:]]*$" <<<"$status"; then
      # Completion can arrive between the two independent topic queries.
      # Re-read the reason after the terminal state, rather than treating an
      # earlier RESET_AUTHORIZED sample as a failed completed reset.
      result=$(timeout -k 2s 3s ros2 topic echo --once \
        --qos-reliability reliable --qos-durability transient_local \
        /brain_robot_visual_control/reason 2>&1) || result=""
      center_process_healthy || return 1
      [[ ! -e "$veto" && ! -L "$veto" ]] || return 1
      if grep -Eq "^[[:space:]]*data: ['\"]?RESET_COMPLETE['\"]?[[:space:]]*$" <<<"$result"; then
        echo "[复位] 六轴已到达软件零点。"
        return 0
      fi
      if grep -Eq '^[[:space:]]*data:' <<<"$result"; then
        echo "[复位] 控制器已停止且未确认到零：${result//$'\n'/ }；不重发回零或失能。" >&2
        return 1
      fi
    fi
    sleep 1
  done
}

request_zero_reset() {
  local result
  result=$(timeout -k 2s 8s ros2 service call /visual_search_controller/reset \
    std_srvs/srv/Trigger '{}' 2>&1) || result=""
  echo "$result"
  if ! grep -Eq 'success=True' <<<"$result"; then
    echo "[复位] 零点复位请求失败。"
    return 1
  fi
  wait_for_zero_reset
}

restart_visual_sequence() {
  echo "[重启] 停止当前视觉流程，保持当前姿态并直接移动到观测姿态..."
  # rclpy service CLI can hang during shutdown after its normal TERM timeout.
  # Bound the disposable caller, never the arm driver or its held pose.
  timeout -k 2s 5s ros2 service call /visual_search_controller/stop \
    std_srvs/srv/Trigger '{}' >/dev/null 2>&1 || true
  timeout -k 2s 5s ros2 service call /servo_node/stop_servo \
    std_srvs/srv/Trigger '{}' >/dev/null 2>&1 || true
  enable_physical_motion || return 1
  start_visual_sequence
}

resume_frozen_sequence() {
  [[ ${RUNTIME_ATTEMPT:-0} -gt 0 && -n "${FROZEN_RESUME_INPUT:-}" &&
     -n "${RUNTIME_PRIOR_LOG_DIR:-}" && -n "${BRAIN_ROBOT_FROZEN_RESUME_SESSION:-}" &&
     -n "${BRAIN_ROBOT_FROZEN_RESUME_PERMIT:-}" ]] || return 1
  # Read-only fresh controller/joint verification and whole-prior-journal
  # classification. This creates a short-lived private permit, no commands.
  timeout -k 2s 25s env PYTHONNOUSERSITE=1 OPENBLAS_NUM_THREADS=1 /usr/bin/python3 \
    "$RUNTIME_RECOVERY_HELPER" verify --result "$LOG_DIR/recovered_frozen_feedback.json" \
    --veto "$BRAIN_ROBOT_FROZEN_RESUME_VETO" --permit "$BRAIN_ROBOT_FROZEN_RESUME_PERMIT" \
    --session "$BRAIN_ROBOT_FROZEN_RESUME_SESSION" --checkpoint "$FROZEN_RESUME_INPUT" \
    --prior-log-dir "$RUNTIME_PRIOR_LOG_DIR" || return 1
  enable_physical_motion || return 1
  local result
  result=$(timeout -k 2s 10s ros2 service call /grasp_lift_executor/resume_frozen \
    std_srvs/srv/Trigger '{}' 2>&1) || result=""
  echo "$result"
  if ! grep -Eq 'success=True' <<<"$result"; then
    echo "[保持] 冻结模型接续未被接受；不回观测、不重新测深、不自动改走其他路线。" >&2
    return 1
  fi
  echo "[接续] 保留原世界中心和原测量时间，从当前实测姿态重新规划；不重放旧轨迹。"
}

resume_current_visual_sequence() {
  # Explicit operator entry only: preserve the recovered camera pose. The
  # controller still acquires/aligns the real target before GRASP_READY.
  local result
  enable_physical_motion || return 1
  result=$(timeout -k 2s 30s ros2 service call /visual_search_controller/resume_current_pose \
    std_srvs/srv/Trigger '{}' 2>&1) || result=""
  echo "$result"
  if ! grep -Eq 'success=True' <<<"$result"; then
    timeout -k 2s 5s ros2 service call /piper_jog_adapter/disarm \
      std_srvs/srv/Trigger '{}' >/dev/null 2>&1 || true
    echo "[保持] 当前姿态接续未被接受；不发送观测/复位轨迹、不失能。"
    return 1
  fi
  echo "[接续] 从当前姿态进入原视觉流程；仍需真实目标对齐和抓取门。"
}

execute_grasp_sequence() {
  echo "[抓取] 请求靠近/抓取；当前状态必须已完成视觉对齐..."
  local result
  result=$(timeout -k 2s 10s ros2 service call /grasp_lift_executor/execute \
    std_srvs/srv/Trigger '{}' 2>&1) || result=""
  echo "$result"
  if ! grep -Eq 'success=True' <<<"$result"; then
    if grep -Fq 'already running' <<<"$result"; then
      echo "[抓取] 抓取序列已在运行；保持当前使能和当前流程。"
      return 0
    fi
    echo "[抓取] 未启动：请确认视觉状态已经进入 ALIGN_COMPLETE（对齐完成）。"
    return 1
  fi
}

stop_motion_hold_enabled() {
  echo "[停止] 停止视觉和 Servo，保持 PiPER 使能与当前位置..."
  timeout -k 2s 5s ros2 service call /visual_search_controller/stop \
    std_srvs/srv/Trigger '{}' >/dev/null 2>&1 || true
  timeout -k 2s 5s ros2 service call /servo_node/stop_servo \
    std_srvs/srv/Trigger '{}' >/dev/null 2>&1 || true
}

reset_zero_sequence() {
  echo "[复位] 停止当前视觉运动，立即开始六轴零点复位..."
  timeout -k 2s 5s ros2 service call /visual_search_controller/stop \
    std_srvs/srv/Trigger '{}' >/dev/null 2>&1 || true
  timeout -k 2s 5s ros2 service call /servo_node/stop_servo \
    std_srvs/srv/Trigger '{}' >/dev/null 2>&1 || true
  enable_physical_motion || return 1
  request_zero_reset
}

return_stage_record() {
  local record="$1"
  # No automatic-return authority outside this original supervisor session.
  [[ -n "${RETURN_RESUME_INTENT:-}" ]] || return 0
  PYTHONNOUSERSITE=1 /usr/bin/python3 -c \
    'import sys; sys.path.insert(0,sys.argv[1]); from piper_return_zero_resume import append_record; append_record(sys.argv[2],sys.argv[3].replace("\\t","\t"))' \
    "$SCRIPT_DIR" "$LOG_DIR" "$record"
}

return_helper() {
  local action="$1" worker rc=0
  shift
  [[ -n "${RETURN_RESUME_INTENT:-}" && -r "$RETURN_RECOVERY_HELPER" ]] || return 1
  start_group "return_${action}" timeout -k 2s 90s env PYTHONNOUSERSITE=1 OPENBLAS_NUM_THREADS=1 \
    /usr/bin/python3 "$RETURN_RECOVERY_HELPER" "$action" --log-dir "$LOG_DIR" \
    --intent "$RETURN_RESUME_INTENT" --session "${RUNTIME_SUPERVISOR_DIR##*/}" \
    --scene-sha "$SUPPORT_SCENE_SHA256" --veto "$RUNTIME_SUPERVISOR_DIR/external_stop.json" \
    --report "$LOG_DIR/return_${action}.json" "$@"
  worker="${PIDS[${#PIDS[@]}-1]}"
  wait "$worker" || rc=$?
  cat -- "$LOG_DIR/return_${action}.log"
  center_process_healthy && (( rc == 0 ))
}

record_return_intent() {
  [[ -n "${RETURN_RESUME_INTENT:-}" ]] || return 0
  local prefix
  prefix=$(ros2 pkg prefix brain_robot_ball_pick) || return 1
  return_helper create --bind "$SUPPORT_SCENE_CONFIG" \
    --bind "$prefix/share/brain_robot_ball_pick/config/cube_task_real.yaml" \
    --bind "$prefix/share/brain_robot_ball_pick/launch/cube_visual_search.launch.py" \
    --bind "$APP_WS/install/brain_robot_pick_place/lib/brain_robot_pick_place/visual_search_controller" \
    --bind "$APP_WS/install/brain_robot_pick_place/lib/brain_robot_pick_place/piper_jog_adapter.py" \
    --bind "$SCRIPT_DIR/start_brain_robot_cube_real.sh" \
    --bind "$RUNTIME_RECOVERY_HELPER" --bind "$RETURN_RECOVERY_HELPER"
}

run_return_zero_only() {
  [[ ${RUNTIME_ATTEMPT:-0} -gt 0 && -n "${RUNTIME_PRIOR_LOG_DIR:-}" ]] || return 1
  echo "[回零接续] 只启动原控制与规划组件；不启动相机、检测、观测或抓取。"
  wait_for_startup_graph return_ready --node /move_group --node /servo_node \
    --node /piper_jog_adapter --node /measured_joint_state_relay \
    --node /visual_search_controller --node /grasp_lift_executor \
    --service /piper_jog_adapter/arm --service /visual_search_controller/reset \
    --service /get_planning_scene --service /apply_planning_scene \
    --service /check_state_validity --service /compute_fk
  wait_for_joint_feedback /piper_moveit_joint_states
  apply_support_scene
  stop_startup_session
  return_helper verify --prior-log-dir "$RUNTIME_PRIOR_LOG_DIR" || return 1
  # The passive check above must prove ALL six axes already enabled. Reuse
  # the original driver latch/adapter handshake, never enable unknown axes.
  enable_physical_motion || return 1
  # Recheck from NEW feedback after the handshake; do not execute a saved path.
  return_helper reset --prior-log-dir "$RUNTIME_PRIOR_LOG_DIR" || return 1
  wait_for_zero_reset || return 1
  disable_after_confirmed_reset || return 1
  SUCCESSFUL_CYCLE_COMPLETE=1
  echo "[完成] 原抓放任务已完成；断流后仅接续回零，实际到零及失能均已确认。"
}

disable_after_confirmed_reset() {
  local result
  if [[ -n "${RETURN_RESUME_INTENT:-}" && -f "$RETURN_RESUME_INTENT" ]]; then
    return_stage_record 'RETURN\tZERO_REACHED' || return 1
    # Once disable begins, ambiguous replies MUST NOT authorize re-enabling.
    return_stage_record 'RETURN\tDISABLE_STARTED' || return 1
  fi
  result=$(timeout -k 2s 5s ros2 service call /piper_jog_adapter/disarm \
    std_srvs/srv/Trigger '{}' 2>&1) || result=""
  if ! grep -Eq 'success=True' <<<"$result"; then
    echo "[收尾] 适配器 disarm 未确认；保持 PiPER 使能。" >&2
    return 1
  fi
  result=$(timeout -k 2s 5s ros2 service call /piper_jog_adapter/disable_motion \
    std_srvs/srv/Trigger '{}' 2>&1) || result=""
  if ! grep -Eq 'success=True' <<<"$result"; then
    echo "[收尾] 运动门关闭未确认；保持 PiPER 使能。" >&2
    return 1
  fi
  result=$(timeout -k 2s 8s ros2 service call /enable_srv piper_msgs/srv/Enable \
    '{enable_request: false}' 2>&1) || result=""
  if ! grep -Eq 'enable_response=True' <<<"$result"; then
    echo "[收尾] 六轴失能反馈未确认；机械臂已回零但按保持使能处理。" >&2
    return 1
  fi
  MOTION_ARMED=0
  echo "[收尾] RESET_COMPLETE 后六轴失能已确认。"
  return 0
}

wait_for_grasp_release_and_finalize() {
  local deadline=$((SECONDS + ${BRAIN_ROBOT_GRASP_WAIT_SECONDS:-900})) status visual_status visual_reason
  echo "[自动] 等待粗定位靠近、可靠中心锁定、精细靠近、缓闭、抬升、释放和撤离完成..."
  while (( SECONDS < deadline )); do
    center_process_healthy || return 1
    # Process startup/discovery has its own bounded allowance; this never
    # extends image/joint freshness or changes any controller success state.
    status=$(timeout -k 2s 12s ros2 topic echo --once \
      --qos-reliability reliable \
      --qos-durability transient_local \
      /brain_robot_grasp/state 2>&1) || status=""
    if grep -Fq 'RELEASE_COMPLETE_HOLDING_SAFE_RETREAT' <<<"$status"; then
      # Report the completed pick/place separately if final return loses CAN.
      # This flag grants no retry, replay, disable or reset bypass.
      PICK_PLACE_COMPLETE=1
      echo "[收尾] 释放与撤离已确认；开始成功路径的安全零点回位。"
      record_return_intent || return 1
      return_stage_record 'RETURN\tZERO_RETURN_ACTIVE' || return 1
      if ! reset_zero_sequence; then
        echo "[收尾] 安全回位失败；保持当前位置和使能，禁止失能。" >&2
        return 1
      fi
      disable_after_confirmed_reset
      return $?
    fi
    if grep -Fq 'FAULT_' <<<"$status"; then
      echo "[抓取] 抓取执行器报告故障：${status//$'\n'/ }" >&2
      return 1
    fi
    if grep -Eq "^[[:space:]]*data: ['\"]?(COARSE_ATTITUDE_SEARCH_HOLDING|WAITING_FOR_MATCHED_RGB_TF|FROZEN_TRAVEL_REVIEW_HOLDING)['\"]?[[:space:]]*$" <<<"$status"; then
      # The worker is retaining the task and planning without joint output.
      # Do not turn that requested hold/search into the old grasp timeout.
      # CAN guard, process health, operator/external stop and FAULT still win.
      deadline=$((SECONDS + ${BRAIN_ROBOT_GRASP_WAIT_SECONDS:-900}))
    fi
    # Search can fault BEFORE the grasp executor starts. Surface its reason
    # instead of spending the 900-second grasp deadline waiting at IDLE.
    visual_status=$(timeout -k 2s 12s ros2 topic echo --once \
      --qos-reliability reliable --qos-durability transient_local \
      /brain_robot_visual_control/state 2>&1) || visual_status=""
    if grep -Eq "^[[:space:]]*data: ['\"]?FAULT['\"]?[[:space:]]*$" <<<"$visual_status"; then
      visual_reason=$(timeout -k 2s 12s ros2 topic echo --once \
        --qos-reliability reliable --qos-durability transient_local \
        /brain_robot_visual_control/reason 2>&1) || visual_reason="reason unavailable"
      echo "[搜索] 控制器报告故障：${visual_reason//$'\n'/ }" >&2
      return 1
    fi
    sleep 1
  done
  echo "[抓取] 等待完整抓取/释放超时；保持当前流程和使能。" >&2
  return 1
}

run_p4_gripper_test() {
  local result status service deadline servo_stop_rc
  echo "[P4仅夹爪] 原位张开100mm→原缓闭策略；不观测、不搜索、不发六轴轨迹、不抬升。"
  wait_for service /grasp_lift_executor/test_gentle_gripper
  # The new driver process has its own enable latch, independent of measured
  # motor-enable bits. Reuse the original true-enable/adapter handoff; this
  # does not request a joint displacement, visual/start, reset or pose.
  # CLI discovery/initialization needs its own acknowledgement budget. This
  # does not change the executor's internal stop or physical-feedback checks.
  if result=$(timeout -k 2s 18s ros2 service call /servo_node/stop_servo std_srvs/srv/Trigger '{}' 2>&1); then
    servo_stop_rc=0
  else
    servo_stop_rc=$?
  fi
  echo "[P4仅夹爪] stop_servo_cli_rc=$servo_stop_rc"
  printf '%s\n' "$result"
  (( servo_stop_rc == 0 )) || return 1
  grep -Eq 'success=True' <<<"$result" || return 1
  enable_physical_motion || return 1
  result=$(timeout -k 2s 10s ros2 service call /grasp_lift_executor/test_gentle_gripper std_srvs/srv/Trigger '{}' 2>&1) || result=""
  echo "$result"
  grep -Eq 'success=True' <<<"$result" || return 1
  deadline=$((SECONDS + 60))
  while (( SECONDS < deadline )); do
    status=$(timeout -k 2s 4s ros2 topic echo --once --qos-reliability reliable \
      --qos-durability transient_local /brain_robot_grasp/state 2>&1) || status=""
    if grep -Fq P4_GRIPPER_TEST_EMPTY_NO_LIFT <<<"$status"; then
      echo "[P4仅夹爪] 到尺寸下界、判为空夹；不抬升、不回零、不失能。"; return 0
    fi
    if grep -Eq 'FAULT_|P4_GRIPPER_TEST_CONTACT_CANDIDATE_NO_LIFT' <<<"$status"; then
      echo "[P4仅夹爪] ${status//$'\n'/ }；无抬升。" >&2; return 1
    fi
    sleep 1
  done
  echo "[P4仅夹爪] 超时，保持使能退出。" >&2; return 1
}

run_p4_sequence() {
  local result status deadline
  if [[ "$P4_PLAN_ONLY" == "1" ]]; then
    echo "[P4预览] 仅从当前反馈姿态规划；不使能、不返回观测、不输出抓取命令。"
  else
    echo "[P4开环] 原观测轨迹后停止搜索，再执行显式冻结的棋盘格/RGB目标。"
    restart_visual_sequence || return 1
  fi
  result=$(timeout -k 2s 10s ros2 service call /grasp_lift_executor/execute \
    std_srvs/srv/Trigger '{}' 2>&1) || result=""
  echo "$result"
  grep -Eq 'success=True' <<<"$result" || return 1
  deadline=$((SECONDS + ${BRAIN_ROBOT_GRASP_WAIT_SECONDS:-900}))
  while (( SECONDS < deadline )); do
    status=$(timeout -k 2s 4s ros2 topic echo --once \
      --qos-reliability reliable --qos-durability transient_local \
      /brain_robot_grasp/state 2>&1) || status=""
    if [[ "$P4_PLAN_ONLY" == "1" ]] && grep -Fq P4_PLAN_READY_NO_EXECUTION <<<"$status"; then
      echo "[P4预览完成] 完整路径通过；未输出抓取命令。"; return 0
    fi
    if [[ "$P4_PLAN_ONLY" == "0" ]] &&
      grep -Eq "^[[:space:]]*data: ['\"]?HOLDING['\"]?[[:space:]]*$" <<<"$status"; then
      echo "[P4] 闭爪反馈及抬升轨迹到位；保持使能。是否夹起需另核实体证据。"; return 0
    fi
    if grep -Fq FAULT_ <<<"$status"; then
      echo "[P4] ${status//$'\n'/ }；保持使能，不自动回零或失能。" >&2; return 1
    fi
    sleep 1
  done
  echo "[P4] 等待超时；不自动回零或失能。" >&2; return 1
}

run_automatic_sequence() {
  if [[ "$P4_OPEN_LOOP" == "1" ]]; then
    run_p4_sequence
    exit $?
  fi
  if [[ -n "${FROZEN_RESUME_INPUT:-}" ]]; then
    echo "[自动] 组件就绪，核验原冻结中心后从当前实测姿态接续；不重新测深或回观测。"
  elif [[ "$RESUME_CURRENT_POSE" == "1" ]]; then
    echo "[自动] 组件就绪，从当前反馈姿态重新识别目标并接入原抓取流程；不返回观测。"
  elif [[ "$STOP_AFTER_TARGET_ACQUIRED" == "1" || "$STOP_AFTER_TARGET_ACQUIRED" == "true" ||
    "$STOP_AFTER_TARGET_ACQUIRED" == "yes" ]]; then
    echo "[自动] 组件就绪，从当前反馈姿态进入观测和搜索；目标有效后在 ALIGN 前停止。"
  else
    echo "[自动] 组件就绪，从当前反馈姿态进入观测、搜索和完整抓取流程。"
  fi
  if [[ -n "${FROZEN_RESUME_INPUT:-}" ]]; then
    if ! resume_frozen_sequence; then
      DISABLE_REQUESTED=1
      echo "[保持] 冻结模型接续核验失败；退出，不回零、不失能或改用新深度。" >&2
      exit 1
    fi
  elif [[ "$RESUME_CURRENT_POSE" == "1" ]]; then
    echo "[接续] 显式从当前反馈姿态进入原视觉流程；不回观测、不复位，不使用上次会话的缓存目标。"
    if ! resume_current_visual_sequence; then
      DISABLE_REQUESTED=1
      echo "[保持] 当前姿态接续未通过；退出，不回退成观测轨迹或自动重试。" >&2
      exit 1
    fi
  else
    if ! restart_visual_sequence; then
      DISABLE_REQUESTED=1
      echo "[保持] 自动观测姿态启动失败；停止新增输出、保持 PiPER 使能并退出，不等待按键。" >&2
      exit 1
    fi
  fi
  if ! wait_for_grasp_release_and_finalize; then
    DISABLE_REQUESTED=1
    if (( ${PICK_PLACE_COMPLETE:-0} )); then
      echo "[保持] 抓取、放回和撤离已完成，但回零/失能未完成；保持当前位置和使能，不自动重试。" >&2
    else
      echo "[保持] 自动抓取未完整成功；不自动回零或失能，退出且不等待按键。" >&2
    fi
    exit 1
  fi
  SUCCESSFUL_CYCLE_COMPLETE=1
  echo "[完成] 深度方块抓取、抬升、同位释放、安全回位和失能均已确认。"
  exit 0
}

run_cube_attempt() {
local startup_started=$SECONDS
local startup_previous=$startup_started
validate_current_pose_resume_mode
validate_p4_mode
check_support_scene_config
check_center_python_environment
verify_moveit_scene_runtime
startup_mark preflight
[[ "$GENTLE_GRIPPER" == "0" || "$GENTLE_GRIPPER" == "1" ]] || fail "温和夹爪标志只接受0或1。"
export BRAIN_ROBOT_GENTLE_GRIPPER="$GENTLE_GRIPPER"
echo "=================================================="
echo " PiPER 实体紫色方块 RGB-D 视觉抓取（一键保护模式）"
echo " 自动启动 CAN、PiPER 驱动、相机、MoveIt、Servo 和检测器"
echo " DDS 使用 UDPv4（禁用易残留锁的 Fast DDS 共享内存传输）"
echo "=================================================="
prepare_logs
if [[ "${recovery_kind:-}" == return_zero_only ]]; then
  # Before starting any controller: the new leaf journal cannot inherit grasp
  # authority. The immutable supervisor intent carries completed release only.
  return_stage_record 'RETURN\tRESUMING_ZERO_ONLY' || return 1
  return_stage_record 'RETURN\tZERO_RETURN_ACTIVE' || return 1
  PICK_PLACE_COMPLETE=1
fi
# Global/image/system cleanup is an explicit maintenance task, not startup work.
check_disk_headroom
start_log_guard
stop_stale_visual_stack
stop_stale_low_level_stack '/piper_single_ctrl([[:space:]]|$)' 'PiPER 低层驱动'
stop_stale_low_level_stack 'ros2 launch brain_robot_ball_pick cube_detector\.launch\.py' '紫色方块检测器'
stop_stale_low_level_stack '/image_tools/cam2image([[:space:]]|$)' '低带宽 RGB 发布器'
startup_mark cleanup
start_startup_session
echo "[1/7] 检查并初始化实体 CAN/机械臂..."
configure_can
startup_mark can
if ! node_exists /piper_ctrl_single_node; then
  p4_gentle_driver=false
  if [[ "$P4_OPEN_LOOP" == "1" || "$GENTLE_GRIPPER" == "1" ]]; then p4_gentle_driver=true; fi
  start_group piper_driver env BRAIN_ROBOT_RECEIVE_TIMING=1 ros2 run piper piper_single_ctrl \
    --ros-args \
    --log-level WARN \
    -p can_port:=can0 \
    -p auto_enable:=false \
    -p gripper_exist:=true \
    -p p4_gentle_gripper:="$p4_gentle_driver" \
    -r joint_states_single:=/joint_states \
    -r joint_ctrl_single:=/joint_commands
else
  echo "[复用] 已检测到 /piper_ctrl_single_node"
fi
wait_for_joint_feedback /joint_states
wait_for_startup_graph driver_ready --service /enable_srv
if (( ${RUNTIME_ATTEMPT:-0} > 0 )) && [[ -z "${FROZEN_RESUME_INPUT:-}" && "${recovery_kind:-}" != return_zero_only ]]; then
  echo "[续跑核验] 只读检查控制器无故障、CAN 模式及当前关节静止；不清错、不回零。"
  PYTHONNOUSERSITE=1 OPENBLAS_NUM_THREADS=1 /usr/bin/python3 "$RUNTIME_RECOVERY_HELPER" verify \
    --result "$LOG_DIR/recovered_feedback.json" --veto "$RUNTIME_SUPERVISOR_DIR/external_stop.json" ||
    fail "恢复后的真实状态未通过；不自动续跑。"
fi
if [[ "$P4_OPEN_LOOP" == "1" || "$GENTLE_GRIPPER" == "1" ]]; then
  check_startup_driver_mode
  echo "[夹爪] 复用真实反馈与状态、0.5 N·m温和缓闭；六轴靠近路径不变。"
fi
startup_mark driver_ready
start_can_health_guard
if command -v candump >/dev/null 2>&1; then
  # Passive evidence: correlate SDK calls with actual gripper control and
  # legacy/new-firmware feedback, without transmitting diagnostic commands.
  # Capture all frames on this passive socket.  can-utils filters are
  # positional arguments; a comma-separated filter after the interface can
  # silently omit 0x159 on some releases.  Parse 0x159/0x2A8/0x3A7 later.
  start_group gripper_can candump -L can0
fi

echo "[并行] 提前启动规划与视觉控制栈；适配器保持未放行，仍须通过全部检查才运动。"
# The old stack has already been stopped above. The adapter starts disarmed
# with motion_enabled=false; no start/enable/arm service is called here.
start_group visual_stack env LD_LIBRARY_PATH="$MOVEIT_SCENE_PATCH_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  ros2 launch brain_robot_ball_pick cube_visual_search.launch.py

if [[ "${recovery_kind:-}" == return_zero_only ]]; then
  run_return_zero_only
  return $?
fi

echo "[2/7] 检查并启动深度相机..."
if ! node_exists /camera/camera; then
  start_astra_camera
else
  echo "[复用] 已检测到 /camera/camera"
fi
wait_for_actual_frame /camera/depth/image_raw "深度图像"
startup_mark depth_frame

if [[ "$DEPTH_ONLY_TARGET" == "1" || "$DEPTH_ONLY_TARGET" == "true" ||
  "$DEPTH_ONLY_TARGET" == "yes" ]]; then
  echo "[3/7] 深度-only模式：跳过紫色 RGB 检测器。"
else
  echo "[相机] 启动独立 V4L2 RGB（320x240@5 Hz），Astra UVC 保持关闭。"
  start_rgb_camera
  wait_for_actual_frame /camera/color/image_raw "RGB 图像"
  echo "[3/7] 启动紫色方块 RGB-D 检测..."
  start_group cube_detector ros2 launch brain_robot_ball_pick cube_detector.launch.py
fi
startup_mark rgb_and_detector
start_camera_health_guard

echo "[4/7] 批量核验 MoveIt、Servo 和真机保护适配器..."
local -a graph_requirements=(
  --node /move_group --node /servo_node --node /piper_jog_adapter --node /measured_joint_state_relay
  --node /grasp_lift_executor --node /depth_cube_probe --node /pointcloud_tf_gate
  --service /piper_jog_adapter/arm --service /visual_search_controller/reset
  --service /piper_jog_adapter/pause_for_observation
  --service /grasp_lift_executor/execute
  # MoveGroup's node appears before its scene capabilities finish loading.
  # Wait here using the shared observer, not inside the scene handshake budget.
  --service /get_planning_scene --service /apply_planning_scene --service /compute_fk)
if [[ "$P4_OPEN_LOOP" == "0" && "$DEPTH_ONLY_TARGET" == "0" ]]; then
  graph_requirements+=(--node /cube_center_estimator)
fi
if [[ "$RESUME_CURRENT_POSE" == "1" ]]; then
  graph_requirements+=(--service /visual_search_controller/resume_current_pose)
fi
if [[ -n "${FROZEN_RESUME_INPUT:-}" ]]; then
  graph_requirements+=(--service /grasp_lift_executor/resume_frozen)
fi
wait_for_startup_graph visual_ready "${graph_requirements[@]}"
startup_mark graph_ready

echo "[5/7] 检查完整 MoveIt 反馈和自体过滤 TF..."
wait_for_joint_feedback /piper_moveit_joint_states
wait_for_tf_validated_pointcloud
wait_for_filtered_pointcloud
apply_support_scene
startup_mark feedback_tf_scene
echo "[地图] 已验证相机到基座 TF；腕部相机的深度点云不写入 Octomap，避免夹爪自体障碍。"
if [[ "$DEPTH_ONLY_TARGET" == "1" || "$DEPTH_ONLY_TARGET" == "true" ||
  "$DEPTH_ONLY_TARGET" == "yes" ]]; then
  echo "[6/7] 深度几何门控已启动；无需 RGB 调试窗口。"
else
  echo "[6/7] 打开识别窗口..."
  start_group debug_image_view ros2 run image_view image_view --ros-args -r image:=/brain_robot_vision/debug_image
  # This display depends on successful RGB-D registration, which may be
  # unavailable at the previous near-grasp pose. Do not deadlock the move to
  # observation on that downstream visualization. Real input, TF, feedback,
  # scene and executor depth/target gates remain independently mandatory.
  wait_for_actual_frame /camera/color/image_raw "识别窗口的真实 RGB 输入"
  echo "[显示] 调试叠图就绪后自动显示；不以深度注册叠图阻塞前往观测位。"
fi
startup_mark debug_frame
check_startup_final "${graph_requirements[@]}"
stop_startup_session
startup_mark startup_final
echo "[7/7] 全部组件已就绪。"
echo "[耗时] 本轮组件启动及核验 $((SECONDS - startup_started)) 秒（不含去观测姿态）。"
echo
if [[ "$STARTUP_CHECK_ONLY" == 1 ]]; then
  echo "[只核验] 启动检查通过；未调用使能、运动、夹爪或抓取入口。"
  return 0
fi
if [[ "$P4_GRIPPER_TEST_ONLY" == "1" ]]; then
  run_p4_gripper_test
  exit $?
fi
if [[ "$STOP_AFTER_TARGET_ACQUIRED" == "1" || "$STOP_AFTER_TARGET_ACQUIRED" == "true" ||
  "$STOP_AFTER_TARGET_ACQUIRED" == "yes" ]]; then
  echo "[搜索诊断] 目标稳定有效后在 ALIGN 前停止；默认完整任务路径不变。"
  timeout -k 2s 5s ros2 param set /visual_search_controller stop_after_target_acquired true ||
    fail "无法启用目标有效即停止门；拒绝启动真机搜索。"
fi
run_automatic_sequence
}

runtime_operator_stop() {
  RUNTIME_CANCELLED=1
  if [[ -n "${RUNTIME_ATTEMPT_PID:-}" ]]; then
    kill -TERM "$RUNTIME_ATTEMPT_PID" 2>/dev/null || true
  fi
}

runtime_supervisor_cleanup() {
  if [[ -n "${RUNTIME_ATTEMPT_PID:-}" ]]; then
    kill -TERM "$RUNTIME_ATTEMPT_PID" 2>/dev/null || true
    wait "$RUNTIME_ATTEMPT_PID" 2>/dev/null || true
  fi
  if [[ -n "${watcher:-}" ]]; then
    kill -TERM "$watcher" 2>/dev/null || true
    wait "$watcher" 2>/dev/null || true
  fi
}

run_runtime_supervisor() {
  local result=1 ready_deadline log_dir current_scene_sha watcher="" RUNTIME_ATTEMPT_PID=""
  local RUNTIME_CANCELLED=0 RUNTIME_ATTEMPT=0 RUNTIME_SUPERVISOR_DIR
  local FROZEN_RESUME_INPUT="" RUNTIME_PRIOR_LOG_DIR="" recovery_kind="" RETURN_RESUME_INTENT=""
  local RUNTIME_STOP_OBSERVER_PID=""
  [[ "$CAN_AUTO_RESUME" == 0 || "$CAN_AUTO_RESUME" == 1 ]] || fail "CAN 自动续跑标志只接受0或1。"
  [[ "$CAN_RESUME_MAX" == unlimited || "$CAN_RESUME_MAX" =~ ^(0|[1-9][0-9]{0,5})$ ]] ||
    fail "CAN 自动续跑次数须为 unlimited 或0～999999的整数。"
  [[ -r "$RUNTIME_RECOVERY_HELPER" ]] || fail "缺少 CAN 续跑核验程序：$RUNTIME_RECOVERY_HELPER"
  # Explicit diagnostic/P4 paths never acquire implicit retry authority.
  if [[ "$STARTUP_CHECK_ONLY" == 1 || "$CAN_AUTO_RESUME" == 0 || "$P4_OPEN_LOOP" != 0 || "$DEPTH_ONLY_TARGET" != 0 ||
    "$STOP_AFTER_TARGET_ACQUIRED" != 0 ]]; then CAN_RESUME_MAX=0; fi
  mkdir -p -- "$LOG_ROOT" || fail "无法创建运行期恢复记录目录。"
  RUNTIME_SUPERVISOR_DIR=$(mktemp -d "$LOG_ROOT/cube_supervisor_$(date +%Y%m%d_%H%M%S)_XXXXXX") ||
    fail "无法创建独立恢复记录目录。"
  RETURN_RESUME_INTENT="$RUNTIME_SUPERVISOR_DIR/return_zero.intent"
  if can_resume_enabled; then
    export BRAIN_ROBOT_FROZEN_RESUME_SESSION="${RUNTIME_SUPERVISOR_DIR##*/}"
    export BRAIN_ROBOT_FROZEN_RESUME_VETO="$RUNTIME_SUPERVISOR_DIR/external_stop.json"
  fi
  trap runtime_supervisor_cleanup EXIT
  trap runtime_operator_stop INT TERM
  if can_resume_enabled; then
    [[ -x "$RUNTIME_STOP_OBSERVER" ]] || fail "缺少外部停止观察器；请先完成构建。"
    "$RUNTIME_STOP_OBSERVER" "$RUNTIME_SUPERVISOR_DIR/watcher.ready" \
      "$RUNTIME_SUPERVISOR_DIR/external_stop.json" \
      > "$RUNTIME_SUPERVISOR_DIR/watcher.log" 2>&1 &
    watcher=$!
    RUNTIME_STOP_OBSERVER_PID="$watcher"
    ready_deadline=$((SECONDS + 8))
    while [[ ! -f "$RUNTIME_SUPERVISOR_DIR/watcher.ready" ]] && (( SECONDS < ready_deadline && ! RUNTIME_CANCELLED )); do
      kill -0 "$watcher" 2>/dev/null || break
      sleep .2
    done
    if [[ ! -f "$RUNTIME_SUPERVISOR_DIR/watcher.ready" ]] || ! kill -0 "$watcher" 2>/dev/null; then
      kill -TERM "$watcher" 2>/dev/null || true
      wait "$watcher" 2>/dev/null || true
      fail "外部停止观察器未就绪；尚未启动设备。详情：$RUNTIME_SUPERVISOR_DIR/watcher.log"
    fi
  fi
  while (( ! RUNTIME_CANCELLED )); do
    # Recheck after classification and the inter-attempt wait, not just before
    # classification: the observer may have exited during that whole window.
    if can_resume_enabled &&
      { [[ -z "$watcher" ]] || ! kill -0 "$watcher" 2>/dev/null; }; then
      echo "[保持] 外部停止观察器不可用；禁止启动下一轮。" >&2
      result=1; break
    fi
    if [[ -f "$RUNTIME_SUPERVISOR_DIR/external_stop.json" ]]; then
      echo "[停止] 已锁存外部停止；不会自动恢复运动。" >&2
      result=1; break
    fi
    (
      trap cleanup EXIT
      trap '[[ -z "$LOG_DIR" ]] || printf "USER_SIGNAL\n" >> "$LOG_DIR/runtime_recovery.journal"; DISABLE_REQUESTED=1; exit 130' INT
      trap '[[ -z "$LOG_DIR" ]] || printf "USER_SIGNAL\n" >> "$LOG_DIR/runtime_recovery.journal"; DISABLE_REQUESTED=1; exit 143' TERM
      trap 'DISABLE_REQUESTED=1; exit 75' USR1
      run_cube_attempt
    ) &
    RUNTIME_ATTEMPT_PID=$!
    if wait "$RUNTIME_ATTEMPT_PID"; then result=0; else result=$?; fi
    if (( RUNTIME_CANCELLED )); then
      wait "$RUNTIME_ATTEMPT_PID" 2>/dev/null || true
      RUNTIME_ATTEMPT_PID=""
      result=130; break
    fi
    RUNTIME_ATTEMPT_PID=""
    (( result != 0 )) && can_resume_budget_available || break
    # Only our normal fault exit or explicit CAN-pause exit can be retried.
    # SIGKILL, a crash, an operator signal or an unknown exit must not restart.
    (( result == 1 || result == 75 )) || break
    if [[ -z "$watcher" ]] || ! kill -0 "$watcher" 2>/dev/null ||
      [[ -f "$RUNTIME_SUPERVISOR_DIR/external_stop.json" ]]; then
      echo "[保持] 外部停止已锁存或观察器退出；禁止自动续跑。" >&2
      break
    fi
    [[ -r "$RUNTIME_SUPERVISOR_DIR/attempt_${RUNTIME_ATTEMPT}.logdir" ]] || break
    log_dir=$(<"$RUNTIME_SUPERVISOR_DIR/attempt_${RUNTIME_ATTEMPT}.logdir")
    current_scene_sha="${SUPPORT_SCENE_SHA256:-}"
    [[ ! -r "$log_dir/support_scene.sha256" ]] || current_scene_sha=$(<"$log_dir/support_scene.sha256")
    if ! PYTHONNOUSERSITE=1 /usr/bin/python3 "$RUNTIME_RECOVERY_HELPER" classify \
      --log-dir "$log_dir" --result "$log_dir/runtime_recovery_decision.json" \
      --prior-checkpoint "$FROZEN_RESUME_INPUT" --return-intent "$RETURN_RESUME_INTENT" \
      --session "${RUNTIME_SUPERVISOR_DIR##*/}" --scene-sha "$current_scene_sha"; then
      echo "[保持] 本次不满足原闭爪前或已释放撤离后的回零接续条件；保留日志并停止。" >&2
      break
    fi
    FROZEN_RESUME_INPUT=$(PYTHONNOUSERSITE=1 /usr/bin/python3 -c \
      'import json,sys; r=json.load(open(sys.argv[1])); assert r["eligible"]; print(r.get("checkpoint",""))' \
      "$log_dir/runtime_recovery_decision.json") || break
    RUNTIME_PRIOR_LOG_DIR="$log_dir"
    recovery_kind=$(PYTHONNOUSERSITE=1 /usr/bin/python3 -c \
      'import json,sys; print(json.load(open(sys.argv[1]))["resume_kind"])' \
      "$log_dir/runtime_recovery_decision.json") || break
    case "$recovery_kind" in
      observation_replan) RESUME_CURRENT_POSE=0 ;;
      fresh_reacquire|frozen_model) RESUME_CURRENT_POSE=1 ;;
      return_zero_only) RESUME_CURRENT_POSE=0 ;;
      *) echo "[保持] 未识别的恢复阶段；禁止自动运动。" >&2; break ;;
    esac
    ((RUNTIME_ATTEMPT += 1))
    if [[ "$recovery_kind" == return_zero_only ]]; then
      echo "[自动恢复 $RUNTIME_ATTEMPT/$CAN_RESUME_MAX] 抓放与撤离已完成；恢复反馈并核验整条原零点路径后，只接续回零和收尾，不启动相机搜索、不重抓。"
    elif [[ "$recovery_kind" == observation_replan ]]; then
      echo "[自动恢复 $RUNTIME_ATTEMPT/$CAN_RESUME_MAX] 断流发生在观测途中；恢复并核验反馈后，从当前实测姿态重新规划尚未完成的原观测目标，不重放旧轨迹。"
    else
      echo "[自动恢复 $RUNTIME_ATTEMPT/$CAN_RESUME_MAX] 旧输出已停止；恢复 CAN 后从当前实测姿态重新识别、规划，不回观测、不重放旧轨迹。"
    fi
    sleep 1
  done
  runtime_supervisor_cleanup
  trap - EXIT INT TERM
  return "$result"
}

run_runtime_supervisor
