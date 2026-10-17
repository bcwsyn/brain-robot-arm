# 整体抬离规划、J4永久正界与尚未执行的实体恢复

**最新状态以[authorization_and_status.json](authorization_and_status.json)为准。** 用户“不恢复上限”已落实：原task正J4上界0.80→1.20rad，负界-.80/其他五轴/靠近/门/生产TF/TCP/固件不变。配置不在退出时恢复旧界。这不是移除全部限位。

## 为什么不能把旧任务限位当硬件极限

- 官方本地`reference/vendor_docs/PiPER机械臂用户手册V1.1.0.pdf`：J4±102°；PDF不入Git。
- 当前实际URDF：J4±1.745rad，约±100°，不是本轮硬件回读。
- 历史0x473固件记录原值±1000，官方SDK消息字段单位为0.1°，即±100°；该字段不能套用其他反馈的0.001°。没有重新查询/写入固件。
- 旧task±.8rad约±45.8°是项目主动收窄的包络。当前实测J4约1.0035rad，因此原Pilz报起点界外；不是机械臂不能达到该姿态。

## 隔离规划：未运动

原域78、原模型/MoveIt、没有CAN/执行发布器。用户否决的“先独立收J4”彻底取消，改核对全开、朝向不变的整工具沿baseZ抬升。

| 正J4规划界 | Z+50mm | Z+80mm | Z+100mm |
| --- | --- | --- | --- |
| 1.01rad，仅容纳起点 | 9.09% | 6.25% | 4.76% |
| 1.20rad | 100%/10点 | 100%/12点 | 100%/14点 |

100mm规划峰值J4=1.173286891rad，其余原任务界通过；高位再回checkpoint08已60/60合格的实际A姿态，全路径324点/32.255944秒。返回中模型工具基座Z为.15727–.19910m，不是物理指尖净空证明。父分析完成rc0与MoveIt子收尾-11分别保留。

[summary.json](summary.json)、[profile_1_01.json](profile_1_01.json)、[profile_1_20.json](profile_1_20.json)是在用户最新要求之前生成的历史分析，因此其中“生产未改/临时退出恢复.8/原task拒绝”是当时事实，不回写伪造；后续永久修改和115测试见最新状态文件。原[规划档案](runtime_originals.tar.gz)14成员/64,805B全部SHA回读，[manifest](runtime_manifest.json)可核验。

## 已做的最小修改与验证

仅原cube_task_real.yaml J4正界，规范/活动副本SHA均b0f50cfb97a40363e598bd29bc458823ccf2fba580f710e7fb4e1c50131b5558；[生产SHA](production_SHA_current.json)18路径中两配置变化、其余16保持。原launch已有同源传参，未改launch/adapter/executor或重建C++。

新增`test_j4_calibration_envelope.py`直接用本处原完整轨迹验证原task检查与adapter接收，50/80/100mm在新界接受、旧.8拒绝；连同原夹爪模型/adapter/replay共[115 passed/1.55秒](permanent_cap_tests.txt)，包装2.205201秒。测试通过不是实际运动通过。

## 为什么还没上抬/返回或补新A

实机调用被权限审核在创建进程前拒绝：用户明确不恢复旧界，但尚未明确批准**整臂baseZ+100mm→停稳查看原图→原MoveIt/adapter高位返回上次合格A**的具体动作。没有启动driver/ROS、发送运动或开闭/使能失能，也没有换工具绕过或重试。需请求这一具体动作的确认；批准后重新读取实际反馈并完整规划，不能直接发布历史轨迹。

本轮被动SDK末59fresh/六true/99.6mm/q不变仅10:25离散快照，完整rc2保留，不是持续现态。新04B已在checkpoint11保存并释放，**新04A仍缺**，训练合格A2/5+独立07 1/1不变，05/06仍待补。未拟合/部署新TF或新增自主抓取成功。

配置前备份、测试、原SDK和**未执行**的原工具编排草案在[permanent_cap_pre_motion.tar.gz](permanent_cap_pre_motion.tar.gz)，[7成员SHA](permanent_cap_manifest.json)全部回读。草案不是新增生产入口。首轮归档脚本误写SDK路径大小写而失败，空包移回私有目录保留、未删原数据；修正后生成此完整包，不当设备故障。

回退只需按明确指令将规范/活动原task的J4正界1.20改回.80（其余不动），前份在包中；**不能自行在退出时回退**。Git仅本地、未推送，供应商PDF/固件/二进制不提交。
