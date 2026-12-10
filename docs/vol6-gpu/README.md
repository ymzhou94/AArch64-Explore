# 第六卷：Apple GPU 架构

> 原始文档：`vol6 GPU.nb.pdf`（共 385 页，提取图表 176 幅）  
> [🏠 返回项目总目录](../../README.md)

## 分节目录

| 分节 | 原文页码 | 主要章节 | 阅读 |
| :---: | :---: | :--- | :---: |
| 第 01 部分 | p.1–11 | GPU v0.93 / Mathematica 设置（若你阅读的是 PDF，则本节内容无关） / 引言 / 时间维度上的并行——固定调度 | [阅读](part_01.md) |
| 第 02 部分 | p.11–20 | 空间并行性——“象限”（Quadrants） / Kernel、Threadgroup 与 Warp，天哪！ | [阅读](part_02.md) |
| 第 03 部分 | p.20–34 | GPU 地址空间 / 全局（`device`）地址空间 / 每通道（per-lane）“地址空间” / 暂存器存储（Scratchpad） | [阅读](part_03.md) |
| 第 04 部分 | p.34–52 | nVidia Kepler（2012） / 多内核提交（Multiple Kernel Submission） / 计算能力的改进 / 2013 年 CUDA 更新 | [阅读](part_04.md) |
| 第 05 部分 | p.52–69 | PowerVR 2016 / PowerVR 2019 / PowerVR 2020+ / 题外话：Intel 2012 | [阅读](part_05.md) |
| 第 06 部分 | p.69–84 | nVidia Turing 2018 / 光线追踪（Ray Tracing） / Tensor Core / 图形处理（Graphics） | [阅读](part_06.md) |
| 第 07 部分 | p.84–96 | nVidia Ada Lovelace（2023 年） / 从这段历史中得出的结论 / 概念性结论 / 未来产品结论 | [阅读](part_07.md) |
| 第 08 部分 | p.96–109 | Apple 的实现 / 引言 / 调度——面临哪些问题？ | [阅读](part_08.md) |
| 第 09 部分 | p.109–120 | 第 09 部分 | [阅读](part_09.md) |
| 第 10 部分 | p.120–142 | Kernel 流（Kernel Flow） / 再谈 Kernel 流（将所有依赖解析移至固件）— 2019 | [阅读](part_10.md) |
| 第 11 部分 | p.142–158 | 第 11 部分 | [阅读](part_11.md) |
| 第 12 部分 | p.158–174 | 指令流（Instruction Flow） | [阅读](part_12.md) |
| 第 13 部分 | p.174–192 | 指令（Instructions） / 推测式 GPU 谓词执行 / 执行零开销格式转换的指令 / 非流水线化浮点单元 | [阅读](part_13.md) |
| 第 14 部分 | p.192–209 | 寄存器堆与操作数缓存（The Register File and Operand Cache） | [阅读](part_14.md) |
| 第 15 部分 | p.209–227 | 第 15 部分 | [阅读](part_15.md) |
| 第 16 部分 | p.227–243 | 指令格式 | [阅读](part_16.md) |
| 第 17 部分 | p.243–258 | 置换指令（Permute Instructions） / QoS | [阅读](part_17.md) |
| 第 18 部分 | p.258–274 | 回顾 / 数据缓存问题 | [阅读](part_18.md) |
| 第 19 部分 | p.274–291 | 第 19 部分 | [阅读](part_19.md) |
| 第 20 部分 | p.291–306 | TLB 问题 | [阅读](part_20.md) |
| 第 21 部分 | p.306–321 | 部分基准数据与未来改进方向？ / 局部性（Locality） / 乱序执行（OoO） / FP64 支持 | [阅读](part_21.md) |
| 第 22 部分 | p.321–337 | 纹理问题 / （2014）纹理状态缓存（Texture State Cache） / （2020）无绑定纹理（Bindless Textures） / （2015）LoD 地址计算（Address Calculation for LoD） | [阅读](part_22.md) |
| 第 23 部分 | p.337–358 | 光线追踪（Ray Tracing） | [阅读](part_23.md) |
| 第 24 部分 | p.358–375 | 其他图形细节 / (2012) Apple 的 TBDR 实现 / (2017) 片元生成 / 曲面细分（Tessellation） | [阅读](part_24.md) |
| 第 25 部分 | p.375–385 | 未来的可能性（以及对现有硬件的“滥用”） / 我们能从竞争对手身上学到什么？ / 值得参考的相关代码 | [阅读](part_25.md) |
