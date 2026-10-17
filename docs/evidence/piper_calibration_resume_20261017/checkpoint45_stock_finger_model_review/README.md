# checkpoint45：原装夹指实物与当前模型结构核对

结论：用户侧照和“原装，未改动或贴垫”的现场说明支持当前夹指模型的结构对应，未发现明显型号错配；没有证明实际夹持参考已标定，也没有新运动／部署许可。

## 新证据及边界

照片可见两黑色夹指、内侧、紫方块及腕部安装，宽肩、弧形收窄、窄端和背面长凹槽与网格定性对应。照片原件仅在用户聊天消息中可见，本地原图未取得，原图SHA为空；本目录没有原图，也没有重新生成或编辑用户照片。模型三视图不是实物图，不作像素配准／毫米测量或标定通过依据。原装确认不能证明制造误差、安装原点或实际接触位置。

## 实际加载模型（仅离线）

原入口仍为`/home/johnwick/start_brain_robot_cube_real.sh`，launch使用`piper_with_gripper_moveit/config/piper.urdf.xacro`及实际ament包`piper_description`。调用既有`export_calibration_bundle.load_installed_model()`和`review_jaw_scene.jaw_triangles_tool/finger_structure`，未初始化ROS或访问设备。生成URDF的SHA256为`0b41516e87e9bafd2a1e9b2821666ac1f24e5641131b8062134520aae0326d82`，与checkpoint24一致。具体网格／xacro／launch／配置来源SHA见model_inspection.json。

![当前模型的离线三视图](installed_finger_three_views.png)

图中六关节及半开口取零只是模型诊断姿态，不声称为当前实测姿态。link6→gripper_base为恒等；两夹指关节起点Z=135.8mm、相反平移。单指轴向模型范围约59.2999–135.8mm，即自身轴向跨度约76.5mm；135.8mm不是夹指自身长度。

模型最前端相对内平面的Z范围125.7778–135.8mm，其面积加权质心中点约[0,0,130.5896]mm，距模型远端平面5.2104mm。该点仅为明确可复核的模型几何候选，不是唯一物理夹持中心，不证明立方体中心应该固定落于此点，不代替实际c_G标定。未选入配置、未部署、approved=false；禁止凭此直接写入5.21mm补偿或放行实机。

## 保持及下一步

- 八生产文件SHA与43一致；没有代码／算法／TF／TCP／限位／碰撞／力矩改动，没有相机、SDK、CAN、使能失能或运动命令。
- 41普通AUTO1中心链仅离线；实际夹持参考未验收，训练仍2/5，07保持独立；未拟合或重做9＋1安装标定，也没有新A/B。
- 44缺结构证据的等待已被新照片解除，目标active、未完成。不再要求刻线／固定挡块或同一侧照。下一应明确完整同点真实采样或实际度量验证流程，获物理范围批准并核验当时真实反馈后才执行；不强扳使能机械臂、不凭历史快照续动、不重复相同失败试验。
- 此轮仅本地归档／提交，不push；保留既有用户工作树变化。

原始离线输出位于`/home/johnwick/brain_robot_logs/finger_photo_model_20261017.dVhaPy/`。本目录保留生成URDF、模型结构报告、照片审阅元数据及三视图，各文件完整性见SHA256SUMS。
