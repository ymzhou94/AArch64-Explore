<!-- nav-bar -->
> **第三卷：SoC 架构与专利分析** — 第 20/20 部分（原 PDF 第 287–296 页）  
> [← 上一节](part_19.md) | [📑 本卷目录](README.md) | [🏠 总目录](../../README.md)

---

## 扩展指令（Additional instructions）

已知 Apple 添加的自定义指令涵盖以下领域：

- AMX
- LZ-FSE（LZ 协处理器以及利用 NEON 硬件实现的 FSE）
- 大整数乘法（Mul53 扩展）：这第三种情况在 https://gist.github.com/TrungNguyen1909/5b323edda9a21550a1621af506e8ce5f 中有所描述，相关的 Twitter 讨论见 https://twitter.com/ntrung03/status/1524613893955665920 。FP64 执行单元内部包含一个 53 位（53b）乘法器，该乘法器也可复用为整数乘法器。Mul53 扩展正是利用了这一点，提供了两条指令：一条返回 106 位乘积的低 53 位，另一条返回高 53 位。你可以将它作为大数（bignum）引擎的一部分，但值得注意的是，Apple（至少目前）并没有在 Accelerate 框架中提供 bignum 支持。因此，它或许是被用于 Apple 的加密模块？

另外三条显然属于自定义的指令则描述于（2021 年）https://patents.google.com/patent/US20220357947A1 《Adler assist instructions》（Adler 辅助指令）中，该专利阐述了一种利用类 SIMD 操作来执行（并加速）Adler-32 校验和计算的方法。Adler 校验和是一种轻量级校验和（虽然健壮性不如 CRC32，但计算速度更快）。Apple 在专利示例中给出的块/数据包大小（block/packet size）为 5552，这与任何标准存储或网络协议似乎都不太匹配。大概这是专门针对某种 Apple 自定义网络协议的优化？（另一种可能是为 AFS 添加某种校验和健壮性机制，但 Adler 恐怕不是个好选择——它太弱了，而且相对于 CRC32 或更强算法所带来的那点额外速度提升似乎也并没有太大实际意义？）

换个角度来看，我们已经观察到 Apple 在簇（cluster）级别放置了以下部件：

- L2 缓存
- AMX
- LZ 引擎（用于内存页压缩）
- 可能还包括 L2 TLB / MMU

那么，在簇级别还能添加些什么呢？我此前已经提出过两项建议：

- 指令解压器（instruction decompressor，支持压缩指令，从而在从 RAM 到 L2 的路径上节省约 30% 的指令空间占用）：技术上可行，但或许不值得投入精力去实现。
- 指令分类与标记（instruction classification and marking，例如用于实现更好的指令融合 / Fusion）。

其他可能的选项包括：

- 加密或压缩加速：其他厂商已经做过这类集成。但 Apple 对最常见的使用场景已有现成解决方案（本地存储的加密由 SSD 控制器负责，网络通信的加密与压缩则通过 DMA 处理）。目前尚不清楚余下的场景是否值得专门定制硬件。
- 正则表达式引擎（regexp engine）：即能够快速扫描内存以查找特定正则表达式模式的硬件引擎。已有不少人用 FPGA 实现过此类设计，IBM 也曾在 SoC 上作为加速器推出过该模块。若再大胆设想一步，Apple 还可以在 L2、SLC（系统级缓存）甚至 DRAM 级别提供一个 map/reduce/filter 引擎，以节省功耗——它本质上是一个极其精简的处理器，负责遍历大规模数据流并以某种方式对其进行转换或归约。该引擎距离 DRAM（或存储、网络）越近，数据搬运开销就越低。这一思路的终极形态就是存内计算（PiM，Processing in Memory），它目前堪称学术界的宠儿——参见（2022 年）https://arxiv.org/pdf/2012.03112.pdf 《A Modern Primer on Processing in Memory》（存内计算现代导论）——但迄今为止鲜有实际商业产品落地。
- IBM z/ 架构中还包含一种“排序（sort）”加速器，但在 Apple 的生态语境下，尚不清楚这是否值得去做。

## 未来（或已放弃）的硬件（Future (or abandoned) Hardware）

以下是我看到的一些尚未转化为已知量产产品（或许永远也不会量产）的有趣构想。

（2015 年）https://patents.google.com/patent/US10671762B2 《Unified addressable memory》（统一可寻址内存）。别被这个名字误导了，它指的并非 GPU 与 CPU 共享内存（RAM），而是更接近惠普 The Machine 或 IBM AS/400 的架构理念。其核心思路（请容我再次提醒，这项专利申请于 7 年前……）是构建由以下三层构成的设备：

- 用于文件系统的“慢速”非易失性存储器（NVM，例如闪存 Flash）
- 作为主容量 RAM 的“快速”非易失性存储器（类似 Optane 或 MRAM？）
- DRAM 缓存

该设计的核心思想在于：使用与文件系统不同的密钥对快速 NVM 进行加密，并且该密钥会在系统复位（reset）时销毁，从而使快速 NVM 在“效果上”表现为易失性内存。其次，在 SoC（使用“常规”虚拟地址）与快速 NVM（使用“内存”虚拟地址）之间传递地址时引入第二级地址转换。这使得快速 NVM 能够使用大页（专利中给出的示例数值为：SoC 页大小 4K，内存页大小 16K）。

我最合理的猜测是，这是 Apple 曾对基于 Optane 的大内存 Mac Pro 所做的一次试探性探索，或者是在评估（假设 Intel 能足够快地降低 Optane 价格）主流 Mac 是否可以搭载更少 DRAM 而配以更多 Optane RAM。

（2016 年）https://patents.google.com/patent/US10573368B2/ 《Memory system having combined high density, low bandwidth and low density, high bandwidth memories》（结合高密度低带宽存储器与低密度高带宽存储器的内存系统）。到了这一步，专利放弃了 NVM，转而假设同时采用两种类型的 DRAM（也许是 HBM 与传统 DRAM？或者是 eDRAM？），并描述了二者的多种封装方案；例如将“快速”DRAM 堆叠安装在 SoC 顶部（类似于 iPhone 的 PoP 封装），同时将“慢速”DRAM 置于 SoC 侧面（就像当前的 M1 以及更早的 A12X 那样）。

（2016 年）https://patents.google.com/patent/US10714425B2 《Flexible system integration to improve thermal properties》（改善热特性的柔性系统集成）。这项专利为未来的 iPhone 设计提出了三种可能方案。按有趣程度排序如下：

- 将逻辑主板直接贴合在屏幕（背面！）。
- 使用芯粒（chiplets）。行业传统共识向来认为，对于小尺寸芯片（例如 iPhone SoC）而言，使用芯粒毫无意义，因为在芯粒之间搬运数据所消耗的功耗比单颗芯片内部更高。但该专利声称，借助芯粒技术，可以将封装中的某些部分采用极限低漏电（同时性能较低）的工艺制造，而另一些部分采用极限高性能的工艺制造，从整体上看，由此节省的功耗将大于芯粒互联带来的额外开销。（不过我不太明白，为什么高性能与低漏电之间的权衡必须在工艺制程层面决定，而不能在各个 IP 模块内部自行解决。）
- 将整颗 SoC 嵌入一整块相变材料（phase change material）之中。这能够提供极大的热惯性（thermal inertia），使 SoC 在因过热而被迫降频之前，以最高性能持续运行相当长的一段时间。除了能够以最高帧率玩更长时间的游戏等应用场景外，该专利还指出，这可以通过让 SoC 更快地完成计算任务然后立即掉电休眠，从而节省总体能耗。（2016 年）https://patents.google.com/patent/US10714425B2 《Flexible system integration to improve thermal properties》（改善热特性的柔性系统集成）。这种更持久的“冲刺”能力对于手机来说或许吸引力有限，但对于笔记本电脑（尤其是 Pro 与 Max 系列笔记本）而言可能很有价值——它类似于 Intel 的 Thermal Velocity Boost 特性（只不过可能持续时间长得多，且长时间运行后的性能回落幅度也小得多）。

## 其他未尽领域（Everything else）

读者诸君，写到这里，我不得不暂时与你告别了（不过你大概率还会想去读一读第 4 卷和第 5 卷！）。M1 SoC 仍有大量特性有待发掘，但我还有其他项目需要推进。

下面我列出了一些自己甚至尚未尝试涉足的领域的线索。我由衷希望有人能接过这项工作，并在我已有成果的基础上继续深挖。针对每个领域，我都给出了人名或专利号作为探索 Apple 相关工作的起点。（这些未必是每个领域最核心的领军人物！他们只是我设法找到的切入点。挖掘的诀窍在于：先找到一个名字，然后顺藤摸瓜——查找与该专利关联的其他专利、同一专利上的其他发明人，依此类推。）按我的经验，这件事并没有唯一最高效的路径。原则上，你会希望按申请日期对专利排序，这通常是最容易看清整体脉络的方式。但实际操作中，往往得先读几篇中期的专利，才能开始看懂哪些部分最为关键，然后再以此为支点向前追溯、向后延伸，搭建出一条时间线，接着再逐一对每份专利进行深度剖析。

## 相机（Camera）

Frank Doepke

## 图像信号处理器（ISP）

如果你想深入了解 ISP / 图像处理方面的内容，可以从 Christopher L. Mills 这个名字入手。其中一项核心基础 ISP 专利是（2012 年）https://patents.google.com/patent/US9743057B2 《Systems and methods for lens shading correction》（镜头阴影校正系统与方法）。同样，可以留意同一天获批的一系列配套专利。

近期我们则看到了（2021 年）https://patents.google.com/patent/US20220253972A1 《Dual-mode image fusion architecture》（双模式图像融合架构），它建立在更早的 2019 年融合专利基础之上，很可能就是 Apple 在 2022 年款 iPhone 上所称的“光像引擎（Photonic Engine）”的核心技术细节。

## 视觉处理单元（VPU）

在计算机视觉方面，我们可以从（2016 年）https://patents.google.com/patent/US20180005344A1 《Configurable Convolution Engine》（可配置卷积引擎）开始看起，该专利似乎将 ISP 升级为了 VPU（Vision Processing Unit，视觉处理单元）。此后它演进为（2017 年）https://patents.google.com/patent/US10176551B2 《Configurable convolution engine for interleaved channel data》（面向交错通道数据的可配置卷积引擎）。这项工作可能后来被并入了 NPU，也可能依然作为 ISP 的一部分以 VPU 的形式保留了下来。

## 神经网络处理器（NPU）

（现已在第 7 卷中进行了更详尽的展开）部分细节可参见：https://github.com/hollance/neural-engine/blob/master/docs/16-bit.md 。Liran Fishel：最初的核心 NPU 专利看起来是（2018 年）https://patents.google.com/patent/US20190340491A1 《Scalable neural network processing engine》（可扩展神经网络处理引擎），同期（同一天）还提交了多项子特性专利。

在 AI 与模型层面，可关注：Peter Zatloukal

## GPU

与 CPU 一样，GPU 专利也经历了多个代际的演进。

一个早期示例是（2011 年）https://patents.google.com/patent/US9727385B2 《Graphical processing unit (GPU) implementing a plurality of virtual GPUs》（实现多个虚拟 GPU 的图形处理单元）。从日期与系统设计来看，这像是 Apple 与 Imagination 密切合作时期的产物——Apple 要求对方在 GPU 中加入特定的功能特性。

最接近“核心母专利”的文献是（2013 年）https://patents.google.com/patent/US20150035841A1 《Multi-threaded gpu pipeline》（多线程 GPU 管线）。如果你沿着该专利上的三个名字——Terence Potter、James Blomgren、Andrew Havlir——追查下去，就能挖出海量后续的 GPU 专利。

## 媒体引擎（Media）

有一些颇具趣味的早期媒体专利，例如（2008 年）https://patents.google.com/patent/US20090257507A1 《System and method for masking visual compression artifacts in decoded video streams》（用于掩蔽解码视频流中视觉压缩伪影的系统与方法）。（这一项让我倍感亲切，因为大约 15 年前我在 QuickTime 团队工作时也做过一模一样的事情——在我的 8 位位块传输器（blitter）中加入蓝噪声（blue noise），以比 Floyd-Steinberg 或类似误差扩散算法更好的效果隐藏色彩抖动（dither）伪影！蓝噪声之所以效果更好，是因为人眼对高频噪声的视觉干扰感远低于误差扩散所产生的低频噪声。）

更具看点的是（2015 年）https://patents.google.com/patent/US9779468B2 《Method for chaining media processing》（媒体处理链式调度方法），它允许将播放视频所需的简单命令串联成链（例如“从此处加载数据”、“将其发送至彼处”），而无需 CPU 的持续干预。

不过，谈到媒体处理时，你真正应该思考的是如何构建一个高效且高质量的编码器（high quality encoder），而这正是所有最有趣的专利所在之处。大致相当于核心基础专利的是（2013 年）https://patents.google.com/patent/US9215472B2 《Parallel hardware and software block processing pipelines》（并行硬件与软件块处理管线）。

目前最值得追索的名字是 Jim C. Chou，其（2014 年）https://patents.google.com/patent/US20160021385A1 《Motion estimation in block processing pipelines》（块处理管线中的运动估计）算是一个极佳的起点（尽管并非最早的专利，此前已有不少相关早期专利）。（如果你顺着 Chou 先生后期的专利往下看，会发现大量明显仅与 Apple Glasses 相关的技术资料……）这一领域的最新前沿之一则是（2019 年）https://patents.google.com/patent/US11343465B2 《Varying audio visual compression based on AI detection or classification results》（基于 AI 检测或分类结果的动态音视频压缩），其中开始利用 NPU 来动态调控压缩策略。（在该专利的案例中，当视频流中检测到人物时，系统会提高 HomeKit 摄像头的编码画质；而在另一篇专利（2018 年）https://patents.google.com/patent/US10764588B2 《Deep quality enhancement of adaptive downscaled coding for image compression》（面向图像压缩的自适应降采样编码深度画质增强）中，则利用神经网络来决定在对视频流连续块进行编码时，从数量庞大［天哪，实在太多了！］的候选项中选择哪一种策略。［至少我认为其核心思路如此，如前所述，这些专利我只能走马观花地略读！］）

## 音频（Audio）

Apple Silicon 上的音频子系统至今仍带着几分神秘色彩。一篇早期专利（2008 年）https://patents.google.com/patent/US8359410B2 《Audio data processing in a low power mode》（低功耗模式下的音频数据处理）讨论了使用专用硬件编解码器（HW codec）与音频 DSP 来处理音频，而非（就像初代 iPhone 时期显然很常见的那样）动用手机的 CPU 来完成这项工作。那颗音频 DSP 究竟承担了多少任务？据下面这条推文串（https://twitter.com/marcan42/status/1569294809948626946）及配套数据（https://github.com/AsahiLinux/linux/issues/53）所提及，除其他功能外，它显然还负责扬声器的均衡（equalization）与保护（在避免烧毁扬声器的前提下，尽可能以最大音量驱动扬声器）。

专利（2018 年）https://patents.google.com/patent/US20200012518A1 《System for scheduling threads for execution》（用于调度线程执行的系统）以及与之关联的两个名字——Richard Witek 与 Peter Eastty——似乎是深入探究这一领域的良好起点。

## 闪存控制器（Flash）

自收购 Anobit 以来，Apple 一直自主设计其闪存控制器。以下这份专利列出了一批相当完整的人名，适合作为探索这一领域技术的起点：（2016 年）https://patents.google.com/patent/US9952779B2 《Parallel scheduling of write commands to multiple memory devices》（面向多存储设备的写命令并行调度）。

## 矢量处理（Vector processing）

如果上述内容都未能吸引你，你是一位纯粹的 CPU 架构爱好者，那么可以去研究一下 Jeffry E. Gonion 的一系列专利，起点为（2004 年）https://patents.google.com/patent/US7395419B1 《Macroscalar processor architecture》（宏标量处理器架构）。该系列专利描述了一套融合多种架构元素的构想：古典矢量处理器（在处理长数组时消除循环与寻址开销）、可变长度 SIMD（类似 SVE），以及多线程高吞吐量计算架构（类似 GPU）。迄今为止 Apple 尚未推出过任何此类量产产品，但 Gonion 先生在这个方向上钻研了大约十年，并且还为 Apple 贡献了其他诸多高性能架构成果。可以想见，这绝不只是他的一时业余爱好！那么这一切后来究竟走向何方？它们是否都会从 AMX 中演化出来？抑或已经全部融入了 SVE 之中？我对其中细节的研究还不够深入，尚不足以形成任何强烈观点——不过，也许你愿意通读这批专利文献，并为我们撰写一份总结？

可供日后参考的资料：https://alastairreid.github.io/papers/sve-ieee-micro-2017.pdf 《The ARM Scalable Vector Extension》（ARM 可伸缩矢量扩展，其中包含指令编码块布局与可扩展方式的相关图示）。

![p293-fig1](../images/vol3/p293_fig1.jpg)

![p294-fig1](../images/vol3/p294_fig1.jpg)

看起来 AMX 将自身限制在了第一级的 `0000` hex 与第二级的 `0000` hex 空间之内（也就是说，每条 AMX 指令的高 8 位均为 `0b0000 0000`）。

ARM 指令集本身已经极其庞大，而随着 SVE/SVE2 和 SME/SME2 的加入，情况更是雪上加霜（此处应有关于“精简（reduced）”指令集的愚蠢哄笑声……）。相关入门介绍资料包括：https://developer.arm.com/documentation/102374/0101/Overview 以及 https://www.arm.com/architecture/learn-the-architecture/a-profile （其中大量内容偏向狭义的技术细节，但请向下滚动至“Vector and Matrix Processing（矢量与矩阵处理）”一节）。Dougall 整理的完整指令列表见：https://dougallj.github.io/asil/index.html （目前尚未完全填充完毕，尤其缺少 SME 部分，但对于展示现有指令的行为图示非常有帮助）。

另一份涵盖所有指令的列表（真的是全部吗？似乎也仍在完善中，缺少少数 SME2 指令，但基本上已齐备）可见：https://docsmirror.github.io/A64/2023-06/sveindex.html ，对于查找某条指令的含义并查看其编码格式十分有用。为了将 SME/SME2 级别的功能塞进寥寥几个比特位中，指令编码变得愈发巴洛克般繁复，但这也催生了时而令人惊叹的巧思与优雅。

在审视这些编码时，一个核心问题是：ARM 何时（或者是否）将不得不效仿 IBM POWER，接受双字（double-word）指令的存在。（当然，你也可以认为 `MOVPRFX` 实际上已经是第一条此类双字指令了……）届时他们是会以一种凌乱凑合的方式强行塞入，还是干脆承认投降，最终转向一种“ARM-X”编码——或许仍维持 32 位定长但经过重新规范化整理，同时对加载/存储模型、OS 与虚拟化管理程序（hypervisor）模型等一并进行类似的规范化重构？

## 射频与无线通信（Radios）

我甚至不打算尝试涉足射频（radio）相关的专利，但毫无疑问，这里存在着一个极为庞大的技术版图——涵盖蓝牙（BT）、Wi-Fi、蜂窝基带（Cellular），以及从 Intel 收购而来的庞大专利组合。

---

> [← 上一节](part_19.md) | [📑 本卷目录](README.md) | [🏠 总目录](../../README.md)
