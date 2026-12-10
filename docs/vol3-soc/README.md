# 第三卷：SoC 架构与专利分析

> 原始文档：`vol3 SoC.nb.pdf`（共 296 页，提取图表 98 幅）  
> [🏠 返回项目总目录](../../README.md)

## 分节目录

| 分节 | 原文页码 | 主要章节 | 阅读 |
| :---: | :---: | :--- | :---: |
| 第 01 部分 | p.1–12 | SoC v0.93 / 贴近核心（Close to the Core） / 内存屏障（Memory Barriers） | [阅读](part_01.md) |
| 第 02 部分 | p.12–22 | 核间内存序问题（毒化位，poison bits） / L2 / L2 对 L1 的监听过滤（snoop filtering） / 休眠态 L2（drowsy L2） | [阅读](part_02.md) |
| 第 03 部分 | p.22–37 | 非包含、非互斥（Non-Inclusive, Non-Exclusive） | [阅读](part_03.md) |
| 第 04 部分 | p.37–47 | MOESI 协议 / 手动管理的缓存（Manually Managed Cache） / 缓存遥测（Cache Telemetry） | [阅读](part_04.md) |
| 第 05 部分 | p.47–59 | 集成式地址转换单元 / L2 缓存行长度 | [阅读](part_05.md) |
| 第 06 部分 | p.59–75 | Fabric + SLC + 内存控制器（Memory Controller） / 引言 | [阅读](part_06.md) |
| 第 07 部分 | p.75–92 | Apple Fabric 的演进 / 2010 年：主要位于内存控制器中的交换结构 | [阅读](part_07.md) |
| 第 08 部分 | p.92–112 | 2012 年：引入 SLC 与精细的分层设计 | [阅读](part_08.md) |
| 第 09 部分 | p.112–127 | 第 09 部分 | [阅读](part_09.md) |
| 第 10 部分 | p.127–142 | 第 10 部分 | [阅读](part_10.md) |
| 第 11 部分 | p.142–156 | (2018) 整合内存互连结构（Consolidated Memory Fabric） | [阅读](part_11.md) |
| 第 12 部分 | p.156–172 | 智能（功能型）DMA（Smart / Functional DMA） / NoC 相关问题（NoC Issues） | [阅读](part_12.md) |
| 第 13 部分 | p.172–189 | 功耗问题 | [阅读](part_13.md) |
| 第 14 部分 | p.189–201 | 全局 SoC 级总结思考（Final SoC-wide thoughts） / 时钟问题（Clock Issues） | [阅读](part_14.md) |
| 第 15 部分 | p.201–218 | 可调试性（Debuggability） / 安全隔区（Secure Enclave） / 簇调度（Cluster Scheduling） / AMX（Apple 矩阵协处理器） | [阅读](part_15.md) |
| 第 16 部分 | p.218–240 | 第 16 部分 | [阅读](part_16.md) |
| 第 17 部分 | p.240–259 | GPU / ISP（图像信号处理器） / 显示流水线（Display Pipe） | [阅读](part_17.md) |
| 第 18 部分 | p.259–276 | 回到缩放（return to scaling） / 中断（Interrupts） / (2010) 功耗状态感知的中断分发 / (2012) 中断的精确时间戳 | [阅读](part_18.md) |
| 第 19 部分 | p.276–287 | 音频（Audio） / 相机（Camera） / 始终在线处理器（Always-on Processor） / 虚拟内存与压缩内存（VM and Compressed Memory） | [阅读](part_19.md) |
| 第 20 部分 | p.287–296 | 扩展指令（Additional instructions） / 未来（或已放弃）的硬件（Future (or abandoned) Hardware） / 其他未尽领域（Everything else） / 相机（Camera） | [阅读](part_20.md) |
