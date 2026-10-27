# 头环识别结果 → PiPER 机械臂通信联调

当前目标：保留 Windows HybridBCI 的蓝牙采集和 P300/SSVEP 识别，将**在线识别结果**转换成任务，交给 Ubuntu ROS 2 执行，并读取执行状态。

```mermaid
flowchart TD
  A[头环] -->|蓝牙：已由用户确认可用| B[Windows HybridBCI]
  B --> C[P300 / SSVEP 在线识别结果]
  C -->|自带终端 TCP：长度头加 JSON| D[Windows 结果中转程序]
  D -->|TCP JSON 指令| E[Ubuntu 22.04 任务网关]
  E -->|ROS 2 Humble 服务| F[仓库现有视觉搜索与抓取节点]
  F --> G[MoveIt / PiPER 驱动 → USB-CAN → 机械臂]
  F -->|ROS 状态话题| E
  E -->|TCP 状态应答| D
```

## 已查明的接口

源码来自用户提供的 [brain-robot-arm](https://github.com/YouNg1x/brain-robot-arm)，下载快照位于 `upstream/YouNg1x-brain-robot-arm-3cb85cd/`，快照提交短哈希为 `3cb85cd`；`repository-metadata.json` 保存仓库元数据。此目录不纳入本项目 Git。

|任务或反馈|仓库现有接口|类型|
|---|---|---|
|开始视觉搜索|`/visual_search_controller/start`|`std_srvs/srv/Trigger`|
|请求抓取|`/grasp_lift_executor/execute`|`std_srvs/srv/Trigger`|
|停止视觉搜索|`/visual_search_controller/stop`|`std_srvs/srv/Trigger`|
|抓取软件停止信号|`/brain_robot_control/emergency_stop`|`std_msgs/msg/Bool`|
|视觉状态|`/brain_robot_visual_control/state`|`std_msgs/msg/String`|
|抓取状态|`/brain_robot_grasp/state`|`std_msgs/msg/String`|

`search` 只请求已有搜索节点开始，不包含真机启动脚本按键 1 的使能、复位和移动到观测姿态。`grasp` 需要新鲜的 `GRASP_READY`；仓库执行器还会检查深度和真机抓取开关。网关不自动打开这些开关。

## 已定位 HybridBCI 结果协议

本机软件实际在 `D:\Desktop\HNNKTechPlatform\package20260824151614`。提供的桌面快捷方式目标为 C 盘不存在的文件。可用 `scripts/start_hybridbci.ps1` 从实际目录启动，未修改原快捷方式。

本地配置确认包含 P300 字符拼写器、SSVEP 虚拟小球 `up/down` 及其他字符选择配置。**这些是可选输出标签，不代表已取得实时结果。** 用户图片为训练准确率曲线，不是在线输出报文。

进一步检查 P300/SSVEP 字符拼写器自带终端中未加密的 Python 模块，已定位 `ipc_socket.tcp_socket_client` 和 `app.ipcclientmodel`。两种终端均为 TCP 客户端，界面默认连接 `127.0.0.1:8000`；消息为 **4 字节大端无符号 payload 长度 + UTF-8 JSON**，长度不含头部。在线结果消息的 `msg` 为 `ipc_algorithm_test`，算法名为 `algorithm_name`，识别编号位于 `result_args.data`。这些结论来自静态程序检查，尚未采集真实在线报文；平台当前端口仍要以实际运行界面/连接为准。

已经实现 `communication/hybridbci_proxy.py`：在自带终端和平台之间双向转发原始字节，同时提取平台发给终端的识别结果。这样保留原终端的刺激、标记与训练控制交互，不另接客户端抢占原连接。默认只记录算法名、结果编号和时间，不保存用户信息，也不发机械臂任务。下面网关的 JSON 是我们定义的任务协议，与厂商的带长度头 JSON 不同。

### 当前优先操作：取得真实在线编号

1. 保持头环通过蓝牙连接到 Windows 平台，打开 P300 或 SSVEP **字符拼写器终端**。本次已核对这两种终端；其他终端需另行核对。
2. 在项目目录 PowerShell 启动中转程序：

```powershell
$py = 'C:\Users\Administrator\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe'
& $py .\communication\hybridbci_proxy.py --upstream-port 8000
```

3. 把**自带终端窗口**工具栏的连接地址改为 `127.0.0.1`、端口改为 `8001`，断开原连接后重新连接。平台服务端仍保持原来的端口；如果不是 8000，修改上面的 `--upstream-port` 参数。中转失败时将终端端口恢复原值即可。
4. 运行在线识别，分别选择几个已知目标。结果应出现在控制台和 `captures/online-results.jsonl`。同时确认原终端仍显示识别结果、刺激标记仍可正常发送。不要只运行训练准确率报告。
5. 用实测的 `algorithm_name` 和 `result_index` 填写 `communication/result_mapping.example.json` 的副本。例如已确认编号含义后才填写 `"results": {"已确认编号": "search"}`。当前示例为空，不预设某个编号对应抓取。

先在 dry-run 网关验证任务映射。显式开启任务转发示例：

```powershell
$env:BCI_BRIDGE_TOKEN = 'local-demo-token-change-me'
& $py .\communication\hybridbci_proxy.py --mapping .\communication\result_mapping.local.json --forward-tasks --gateway-host <任务网关地址>
```

相同算法的连续相同结果仅转发一次，结果变化后才允许再次触发；队列过期、未映射结果和失败请求均不自动重试。`stop` 是软件任务停止信号。此机制需要按真实试次节奏验证，尚不能据此宣称真实头环与机械臂已经打通。

若终端连接失败或没有结果，在线运行时执行 `scripts/inspect_hybridbci.ps1`，查看真实监听端口。当前检查时没有运行中的 HybridBCI 进程，因此无法进行平台联机验收。

## 先验证任务通信

Python 仅使用标准库。Windows 当前没有 PATH 上的 Python；本机可用：

```powershell
$py = 'C:\Users\Administrator\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe'
$env:BCI_BRIDGE_TOKEN = 'local-demo-token-change-me'
& $py .\communication\gateway.py
```

另开 PowerShell，设相同环境变量，发送模拟识别任务：

```powershell
$py = 'C:\Users\Administrator\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe'
$env:BCI_BRIDGE_TOKEN = 'local-demo-token-change-me'
& $py .\communication\send_command.py search --paradigm SSVEP
& $py .\communication\send_command.py status
& $py .\communication\send_command.py stop
```

默认返回 `mode=dry_run`、`visual_state=UNCONNECTED`，仅验证 TCP 与任务格式。状态应答中的 `success` 表示请求处理结果，**不能当作机械臂动作完成**；真实完成情况由状态话题体现。运动请求间隔至少 3 秒，拒绝过期、重复、非法指令。

结果中转程序按显式映射调用 `send_command.send(...)`。目标标签到 `search/grasp/stop` 的对应关系必须用真实在线结果和任务选择界面逐项验证，不预设 `up` 就是机械臂上移。P300 和 SSVEP 都可以作为选择输入，不默认分配其职责。

## Ubuntu 与 ROS 接入

本次已安装微软签名的 WSL 3.0.3，安装日志在 `installers/wsl-install.log`。已启用 `VirtualMachinePlatform`，系统提示**重启生效**。未自动重启，Ubuntu 发行版、ROS、仿真与 USB-CAN 尚未完成安装/验证。

重启后在 PowerShell 继续：

```powershell
& 'C:\Program Files\WSL\wsl.exe' --install -d Ubuntu-22.04
```

首次进入 Ubuntu 时由用户设置 Linux 用户名和密码。Ubuntu 中运行：

```bash
bash /mnt/d/Documents/ChatGPT/touhuan/scripts/install_ros_humble.sh
source /opt/ros/humble/setup.bash
export BCI_BRIDGE_TOKEN='local-demo-token-change-me'
python3 /mnt/d/Documents/ChatGPT/touhuan/communication/gateway.py --host 0.0.0.0
```

先保持 dry-run，Windows 用 `send_command.py --host <Ubuntu-IP> status` 验证跨系统收发；Ubuntu 地址由 `hostname -I` 获取。默认 WSL NAT 下可先尝试 Windows 的 `127.0.0.1` 转发。明确可用地址后再固定配置。不要把此明文 TCP 网关暴露到公网。

确认 PiPER/MoveIt 及应用工作空间构建、启动完成后，source 对应 `install/setup.bash`，再将网关切换为 `--ros`。该选项会调用真实 ROS 服务，当前未在 ROS 环境验收。网关不调用 CAN 使能、不发关节角度，不替代现有运动控制节点。`stop` 会发布软件停止信号并请求视觉停止；TCP 网关串行处理，请求可能被前一 ROS 调用延迟，不能用作物理急停。

完整机械臂软件应复用下载仓库的 `vendor/piper_ros` 与 `piper_ws`，先构建 PiPER 再构建应用；原脚本默认 `/mnt/hgfs/ub/brain_robot_arm` 是 VMware 共享目录，本机 WSL 不能原样照用。安装应用脚本可用环境变量 `BRAIN_ROBOT_SHARED_ROOT` 指向当前下载源码的 `brain_robot_arm` 目录。尚未进行 Ubuntu 编译，不能保证所有依赖已齐全。

WSL 的 USB 设备接入另需 usbipd-win，USB-CAN 型号和 Linux `gs_usb`/SocketCAN 支持必须实测；蓝牙头环继续留在 Windows。机械臂尚未连接本机，所以本次不能验收实机链路。

## 原始 TCP 采集工具

只有确认厂商端口与角色后才使用。例如软件是 TCP 客户端时：

```powershell
& $py .\communication\capture_tcp.py listen --port <已核实端口>
```

软件是服务端时使用 `connect --host <已核实地址> --port <已核实端口>`。每条记录为接收块的时间、十六进制字节和文字预览；接收块不是消息帧。本工具不转发、不解析、不控制机械臂，也不会发送厂商可能要求的握手。不得与自带终端抢占单客户端连接。

## 验证

```powershell
& $py -m unittest discover -s communication -p 'test_*.py' -v
```

当前 9 项测试全部通过。范围：本机 TCP 分段接收与应答、非法帧、鉴权、时间戳、重复任务和冷却限制，以及 HybridBCI 长度帧的拆包/合包、在线结果提取和双向 TCP 中转。中转测试使用模拟平台，确认终端请求和平台应答逐字节保持一致；还通过真实 TCP 验证了“模拟厂商识别结果 → 显式编号映射 → dry-run 任务网关”的完整软件路径。另外 `communication/smoke_test.py` 已启动独立网关进程并通过真实 TCP 客户端验证 `status/search/stop`，记录在 `verification.json`，测试后已关闭进程。未覆盖真实头环输出、Windows→WSL、ROS 服务调用或机械臂实机。

参考：[微软 WSL 安装](https://learn.microsoft.com/en-us/windows/wsl/install)、[WSL USB 接入](https://learn.microsoft.com/en-us/windows/wsl/connect-usb)、[ROS 2 Humble 官方安装源文档](https://github.com/ros2/ros2_documentation/blob/humble/source/Installation/Ubuntu-Install-Debs.rst)。
