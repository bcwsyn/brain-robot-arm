# checkpoint54：启动修复后单次实机走完67路点，最终彩色夹持参考拒绝，未闭爪

用户“现在开始实机测试”。基线4b1fc44；已部署入口9f56f39a…、控制器320985da…、抓取执行器6dd5afc4…保持。本轮不编译/修改生产，原AUTO1、AUTO_START=0看当前原RGB/debug后只键1一次，不P4或重试。CAN根因继续搁置，无重连、接口重建、复位或失能。

## 实际结果

- 无其他控制/采集源；can0 ifindex19 UP/ERROR-ACTIVE，1Mbps/.75，原入口复用。运动前6秒被动SDK60样本/59fresh、静止true/rc0、六使能/末速度0/99.6mm。真实当前q为[-.164322480,.995145312,-1.190029680,.066496528,1.068165896,-.048407100]rad，不用52旧快照代替。
- 23:00:01.117+08 PREPARE，原3点/计划20秒准备轨迹被接受且执行；23:00:19.930 SEARCH/OBSERVE_POSE_REACHED，随后ALIGN、23:00:20.830 GRASP_READY。START_REPLY_FAILED/START_ACK_FAILED均0，已越过52的响应失败环节；不据此宣称DDS全部根因或永久稳定已证。
- 同帧中心配对恢复52次，等待26.666–272.456ms；另1次CENTER_CACHE_MISSING在原0.60秒新鲜度边界拒绝，随后原流程继续，没有为过关放宽门。CENTER_CHECK_REJECT为0。这不是逐帧全量中心精度或真实夹持验收。
- 原粗靠近后因深度质量下降冻结可靠模型，继续原细靠近。23:01:57.457，反馈检查确认路点0–66全部到达，即67/67；实际执行器仍为几何中心/指尖中点模型试验，不退回表面+插入量。
- **23:02:09.281，FAULT_AUTOMATIC_RGB_CAPTURE_UNCONFIRMED_NO_CLOSE**。末多条诊断均`JAW_CAPTURE_COLOR_REFERENCE_OUTSIDE_OR_MISMATCH_NO_CLOSE`；最后故障前RGBD同图戳1792249329172258726，报告uv=(.5375,.825)、capture_reference_covered=0（320x240的名义参考为172,198）。同条深度samples0/qualifiedfalse为并存事实，不把它误说成此次“同帧中心缺失”的直接故障。
- 实际FreshFaceInsideJaws先检查FreshColorCaptureReferenceCovered，false立即返回，后面的最终三维两指检查尚未执行。因此不能说“三维已经合格但仅像素不合格”，也不能凭原图或全路点到达取消闭爪门。没有CLOSING_GRIPPER、夹紧、抬升或释放，末原RGB可见紫块仍在桌面、夹爪张开。

## 收尾与限制

执行器故障后停止本轮，原stop/stop_servo/disarm三success，23:02:37.940控制器STOPPED；仅按本轮ROS_LOG_DIR清理TERM/必要KILL，最后专属控制/记录源均0。记录器精确PID176083 SIGINT rc0。入口会话最终rc1来自代理故障后清理；入口日志只到“从当前反馈姿态移动到观测姿态”，不能说它自行完成了末段故障监督或完整一键收尾。controller自身状态/反馈证实了观测及后续路点。

停止后6秒SDK60样本/59fresh、q全窗范围0、末六使能/速度0/99.6mm；全窗静止false/rc2、errornull如实保留，不为刷通过重采。23:03:04.475末q(rad)=[-.188953408,1.992418792,-1.185267468,.044272872,.359503396,.030527000]。未回安全位，不自动失能，不据此历史快照继续运动。

本轮未触发CAN/相机守护，不是根治证明。原图片维护临时保留16384MiB，实际删除0PNG，journal释放0B；未改变保留策略。累计218RGB/170debug/815中心等计数见assessment.json，不代表逐帧人工审阅；人工查看启动、靠近中途及停止末图。原JSONL/图片/SDK/CAN和日志在私有目录保留，manifest给大小与SHA，Git仅精简摘要/代表图。

ros2-piper-debug用于原实际链路/状态/同帧拒绝的语义核对，summary-first-diagnostics复用有界记录，不重做构建、标定或CAN根因。下一最小项是离线核对原固定彩色闭爪参考(.5375,.825)与当前几何中心/指尖中点链路的一致性；这是待查问题，**不自动删除/放宽彩色门、改点或追加实机**。正式标定及完整抓取目标未完成。

私有原件：`/home/johnwick/brain_robot_logs/start_ack_real_once_20261017.7kTT7K/`。规范代码/运行SHA及用户脏测试保持，本轮只本地提交证据，历史推送审查未完成，未push。
