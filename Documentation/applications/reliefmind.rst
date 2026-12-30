===================
ReliefMind 心理测评
===================

从已安装的 IceWM 或 Xfce 桌面的应用菜单打开 ReliefMind。安装介质的 Live 会话和仅控制台系统
没有安装这个程序。离线安装所需的软件包保存在安装介质的软件包仓库中。

填写与计分
==========

在左侧选择量表，再选择「开始答题」或「开始录入」。右上角可切换简体中文、英文、日文。
在答题页用鼠标或 Alt+1 至 Alt+5 选择选项，可返回修改。填写完后查看结果。分数用于筛查或参考，
请由专业人员结合实际情况解读。

内置问卷包括 PHQ-9、GAD-7、DASS-21、PCL-5 月度标准版，以及按 PHQ 模块得分的
PHQ-15。PHQ-15 的前 13 项回顾过去四周，睡眠和疲倦两项回顾过去两周并将最高两档
合并为 2 分。不适用的经期项目不计分。DASS-21 分别报告乘以 2 后的抑郁、焦虑和压力分。
PCL-5 报告总分及 B、C、D、E 四个症状组的分数，原量表面向具备资质的健康专业人员与研究者。
内置量表的简体中文和日文题目为 ReliefOS 译文，仅供参考。临床评估请使用正式量表。

SDS（Zung 抑郁自评量表）、BDI-II、SCL-90-R、MDQ、HCL-32、Y-BOCS、PSQI 和
ASRS-v1.1 提供手工计分。先用相同版本的正式题本作答，再按编号录入相应的选项或分值。
SCL-90-R 计算三个原始总体指标（GSI、PST、PSDI），常模分和各维度请查阅出版方手册。
Y-BOCS 使用专业人员按原版访谈给出的评分。PSQI 使用按官方指南确定的七项成分分数。
ASRS-v1.1 报告 A 部分的六项筛查结果，B 部分按正式题本随访。

本机记录
========

查看结果时自动保存量表、答题语言、完成时间与汇总分数。右上角的「测评记录」可查看
最近 200 条结果，删除选中记录或清除全部记录。逐题答案只在当前答题时保留，不会保存到文件。
应用本身不上传数据。点击量表来源会在浏览器中打开固定网址。

数据文件位于 ``$XDG_STATE_HOME/reliefmind/history.sqlite3``，
默认使用 ``~/.local/state/reliefmind/history.sqlite3``。
文件由当前账户读取，内容未加密。

量表来源
========

* `PHQ 和 GAD-7 计分、授权及作者说明 <https://www.phqscreeners.com/images/sites/g/files/g10016261/f/201412/instructions.pdf>`_
* `新南威尔士大学 DASS 量表 <https://www2.psy.unsw.edu.au/dass/>`_。S. H. Lovibond 与 P. F. Lovibond，
  *Manual for the Depression Anxiety Stress Scales*，第 2 版，Psychology Foundation，1995 年。
* `美国退伍军人事务部 PCL-5 题本、计分和使用说明 <https://www.ptsd.va.gov/professional/assessment/adult-sr/ptsd-checklist.asp>`_
* `Zung SDS 原始论文 <https://doi.org/10.1001/archpsyc.1965.01720310065008>`_
* `Pearson BDI-II <https://www.pearsonassessments.com/en-us/Store/Professional-Assessments/Personality-%26-Biopsychosocial/Beck-Depression-Inventory-II/p/100000159>`_
  与 `Pearson SCL-90-R <https://www.pearsonassessments.com/en-us/Store/Professional-Assessments/Personality-%26-Biopsychosocial/Symptom-Checklist-90-Revised/p/100000645>`_
* `MDQ 原始论文 <https://doi.org/10.1176/appi.ajp.157.11.1873>`_
  与 `HCL-32 原始论文 <https://doi.org/10.1016/j.jad.2005.05.011>`_
* `Y-BOCS 原始论文 <https://doi.org/10.1001/archpsyc.1989.01810110048007>`_
* `匹兹堡大学 PSQI 题本与计分指南 <https://www.sleep.pitt.edu/psqi>`_
* `Harvard NCS 成人 ADHD 自评量表 <https://www.hcp.med.harvard.edu/ncs/asrs.php>`_
