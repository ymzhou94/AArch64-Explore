<!-- nav-bar -->
> **第七卷：Apple 神经网络引擎（ANE）** — 第 07/07 部分（原 PDF 第 120–122 页）  
> [← 上一节](part_06.md) | [📑 本卷目录](README.md) | [🏠 总目录](../../README.md)

---

## 大概永远没时间去深入研究的杂项，留给其他人跟进

### 需要进一步调研的相机 / ISP 细节

HoG（方向梯度直方图）捕获可用于诸如指示相机未对齐；时序（temporal）处理则可用于诸如自动对焦和长曝光捕获。

其他特性支持在图像之间匹配特征点，从而实现图像防抖（image stabilization）。

三个阶段——固定硬件（fixed hardware）、可配置（configurable）、可编程（programmable）。需要展开说明（Explain）：它可能类似于中值滤波或异常值去除（而池化 pooling 例如可以是局部归一化）。

2015-08-31 https://patents.google.com/patent/US10269095B2 《动态确定图像处理中降噪滤波的滤波强度》（Dynamically determining filtering strength for noise filtering in image processing）

多项专利展示了 ISP 的内部结构，但尚未包含视觉处理（vision processing）部分（因此还不支持可编程性）。

2016-06-30 https://patents.google.com/patent/US9858636B1 《可配置卷积引擎》（Configurable convolution engine）

到了这一代，我们看到了 VPU（视觉处理单元）以及一定的可配置性，但还谈不上真正的可编程性。https://patents.google.com/patent/US9992467B2 《并行计算机视觉与图像缩放架构》（Parallel computer vision and image scaling architecture）

这份专利描绘了愿景，但几乎没有给出细节（从概念上讲属于框架性专利，但实质内容大多为空）。

此时的关键特性包括：

- 乘法器阵列将数据送入加法器阵列
- 8×8 整数乘法器生成 16 位（？）整数。HDR 数据被拆分为 8 位数据的高位平面（high plane）与低位平面（low plane）并分别进行滤波，然后在最后阶段将低位平面左移 8 位并与高位平面相加
- 可编程的数据提取模式，用于从输入流中拉取数据（例如对交错排列的 RGB 数据进行池化以计算亮度 Y，或者分别对 R、G、B 通道进行滤波；以及沿垂直和水平方向横向移动）
- N 元素滤波器在 N 个周期内完成计算。滤波器抽头（filter tap）在时间维度上累加，输出像素则在空间维度上复用
- 滤波系数值广播（？）至所有乘法器并在乘法器内锁存；“乘法器”单元还可以执行比较或减法等其他运算？（或者其输出送入所谓的压缩器 compressor，由后者执行加法 / 比较 / 最小值 / 最大值运算？）
- 能够从输入信号中锁存两个数值，从而执行同位置元素的运算，例如将一幅图像与另一幅图像相减？

2017-04-27 https://patents.google.com/patent/US10176551B2 《面向交错通道数据的可配置卷积引擎》（Configurable convolution engine for interleaved channel data）

通过提供两个引擎来提升性能（它们既可以分别处理图像的上半部分与下半部分，也可以让第一个引擎执行滤波 A 并将其输出送入第二个引擎执行滤波 B）。每个引擎内部又划分为两半，各自处理一半的交错通道数据。

2019-03-19 https://patents.google.com/patent/US20200302582A1 《图像融合架构》（Image fusion architecture，多镜头融合为单幅图像）

2020-04-13 https://patents.google.com/patent/US11488285B2 《基于内容的图像处理》（Content based image processing）

将视觉处理部分从标准 ISP 框图中移除。另见图 5（fig 5）。

- 2020-08-06 https://patents.google.com/patent/US20220044372A1 《支持多模式操作的图像融合架构》（Image Fusion Architecture with Multimode Operations）
- 2021-02-10 https://patents.google.com/patent/US11836889B2 《双模图像融合架构》（Dual-mode image fusion architecture）
- 2021-11-03 https://patents.google.com/patent/US20230138779A1 《用于融合的未畸变图像线性变换》（Linear transform of undistorted image for fusion）
- 2022-03-11 https://patents.google.com/patent/US20230289923A1 《基于机器学习的降噪电路》（Machine learning based noise reduction circuit）

利用“ML”进行降噪——但采用的是专用电路，而非 ANE。

再往后，我们就一路偏题钻进 Vision Pro 相机相关专利里了……

此外还有一些用途和结构未知的“Apple 神经网络引擎（Apple Neural Engine）”。例如 2019-09-25 https://patents.google.com/patent/US11175898B2 《编译机器学习模型代码以在专用处理器上执行》（Compiling code for a machine learning model for execution on a specialized processor）

该专利描述了为 AirPods 上内存容量较低的神经网络引擎进行代码编译！这究竟是用来做什么的？毫无头绪。

2019-02-11 https://patents.google.com/patent/US11410014B2 《面向 AI 应用的可定制芯片》（Customizable chip for AI applications）

该专利描述了一种在 FPGA 上实现的类 ANE 架构，能够针对不同任务进行重配置。其非常强调低功耗（由能量采集或太阳能供电），并且给出的示例网络看起来是基于视觉任务的。或许是用于安防摄像头？又或许是用于 Apple Car，在不消耗过多电量的情况下提供哨兵模式（Sentry mode）？

---

> [← 上一节](part_06.md) | [📑 本卷目录](README.md) | [🏠 总目录](../../README.md)
