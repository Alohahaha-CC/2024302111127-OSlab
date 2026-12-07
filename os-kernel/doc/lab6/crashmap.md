# 六阶段断电预测与实测

测试日期：2026-12-07。预测在首次触发测试前按说明书 WAL 协议推导，实测见 acceptance.log。自测构建复验见 selftest.log。

| 阶段 | 断电位置 | 预测 header.n | 恢复动作 | 预测内容 | 实测 header.n | 实测内容 |
|---|---|---|---|---|---|---|
| 0 | crash.c sys_crash_at，进入事务前 | 0 | 不重放 | OLD-CONTENT | 0 | OLD-CONTENT，PASS |
| 1 | log.c end_op，日志数据循环完成前半（hook(1)） | 0 | 不重放 | OLD-CONTENT | 0 | OLD-CONTENT，PASS |
| 2 | log.c end_op，全部日志数据写完，写头之前（hook(2)） | 0 | 不重放 | OLD-CONTENT | 0 | OLD-CONTENT，PASS |
| 3 | log.c end_op，write_head 完成之后（hook(3)） | >0 | 安装全部日志并清零头 | STAGE-3-COMMITTED | 2 | STAGE-3-COMMITTED，PASS |
| 4 | log.c install_trans(0)，前半原位写完（hook(4)） | >0 | 幂等安装全部日志并清零头 | STAGE-4-COMMITTED | 2 | STAGE-4-COMMITTED，PASS |
| 5 | log.c end_op，全部安装完，清零之前（hook(5)） | >0 | 幂等安装全部日志并清零头 | STAGE-5-COMMITTED | 2 | STAGE-5-COMMITTED，PASS |

当前测试覆盖数据块与 inode 块，因此已提交头 n=2。恢复路径不触发断电钩子，也不 bunpin；启动时没有尚存的内存固定引用。阶段 0～2 的磁盘原位数据没有被未提交事务改动；阶段 3～5 已越过原子提交点，恢复能得到完整新状态。
