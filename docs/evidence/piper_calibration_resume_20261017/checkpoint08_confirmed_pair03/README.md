# new_pair03：确认的新A/B配对，实际缓闭后只读采齐

用户依次确认 **“已摆好，但尚未夹紧”**、局部修复批准 **“同意这个局部修改并重试”**，最后明确 **“已实际夹紧，仍贴桌且始终原位”**。独立记录见[operator_confirmation.json](operator_confirmation.json)。新A来自`f549f38`，不使用旧03失败位置B。

## 已实施和实测

只在原一键脚本`run_p4_gripper_test`首stop_servo终端应答改6→18秒，保留实际返回码/输出；内部3秒与原反馈、限位、碰撞、0.5N·m缓闭、TF/TCP/六轴目标不变。原home入口SHA `65ce1c37e0208569906a0deb421533f6ab1eb1ab262afd0d4256c6b04fc25165`，27定向测试/语法通过；无C++重编，原binary61c8e5d…不变。原失败/回退见归档与前序`da6c27e`。

原入口这次stop响应rc0/success=True，实际缓闭 **99.4→36.6mm**，原终态`P4_GRIPPER_TEST_CONTACT_CANDIDATE_NO_LIFT`。原脚本对候选状态本就返回1，rc1/108.968629秒原样保留；不是“没闭爪”，也不是自主抓取/抬升成功。六轴无新轨迹、无搜索/抬升/失能/复位。36.6mm是接口反馈，不是卡尺验证的物体尺寸或力N。

## 配对数据

- [paired_sources.json](paired_sources.json)：新A60帧全部原质量通过、均匀20帧；B5帧、各自实际q/FK、原戳、C/D中心候选和来源SHA。A为[checkpoint01](../checkpoint01/README.md)，先前坐标审阅为[checkpoint02](../checkpoint02/README.md)。
- [B_portable/manifest.json](B_portable/manifest.json)：19直读资产，5原RGB/原16位深度/Info/时间戳/关节、工厂参数、模型/配置与SDK等。原A50资产/B19资产verify_bundle逐项通过，相同工厂值/相机与生成URDF `0b41516e…`，5帧实际q/FK一致。
- 原B采集rc0/26.273652秒，相机含清理17.636268秒；SDK完整rc2/59fresh保留，但原连续48fresh/4.716218秒静止通过。实际夹紧/贴桌/同点由用户确认，图像只能交叉核对；纯只读B窗口TX0，全部自有源退出。
- 本次顺序为A→手摆→缓闭→B，不伪造B后的“已释放”事实；工具内方块中心`c_G`仍null，等整批联合估计，不用名义tip或开口猜中心。

## 当前进度与下一步

[cohort_overlay.json](cohort_overlay.json)仅替换旧03来源，不回写坏帧/旧B或旧报告：**合格训练A2/5（02、03），独立留出07为1/1，剩04/05/06三个训练位置。** 本组原数据齐全，不等于整批标定批准/≤10mm留出通过；未拟合、未改生产TF/TCP，未用留出择参。自主抓取成功仍0，不能把用户手摆夹紧算自动抓取。

当前保持夹紧、所有自有源退出。已请求下一仅原位张爪，再复用原MoveIt/适配器完整规划返回本次合格A的实际姿态、原检查通过才执行；**未收到具体回复前不自动释放、回位或要求换方块。** 不搜索/抓取、不改默认观测或原门。

## 复现、原件与回退

`runtime_originals.tar.gz`保存150原件2,390,436字节，包括完整原入口/CAN、7RGB见证、原B5帧、SDK/源、原批准patch及回退before、27测试；[runtime_manifest.json](runtime_manifest.json)逐成员SHA回读。`package_confirmed_pair.py`只离线校验/包装，无拟合/ROS/控制；复现需明确修改本机路径，拒绝已存在输出。原16位深度0未填，原件未删除，ELF未提交，Git仅本地未推送。

回退本次修改只恢复`/home/johnwick/brain_robot_logs/calibration_stop_ack_fix_20261017.Bc4RuM/before/`中canonical_start.sh、home_start.sh及定向测试备份，不回退其他已批准变更或用户改动。
