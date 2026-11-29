# Harmonic Control 信号流与功能排布

本文件说明各控件在信号流中的作用位置。0.3 开发轮以当前 RC3 的全部 256 个宿主参数、`HarmonicControlStateV1` 和两条产品模式为兼容基线，覆盖原 RC2 的 185 项。当前阶段从理论和独立 Reference 进入 Runtime、Product 与自动化验证。Python 产生闭式参考夹具，JUCE C++ 承担实时处理和宿主集成。

在 **DSP Lab → Input** 把 **HC Order Engine** 切到 **H1-H10**，或加载随包 XML 预设。主插件右上角的 **Open presets folder** 可打开用户预设目录。复制 XML 后用 **Refresh list** 刷新。附带的日常设置从原路径和干净的模块状态开始，新增控制由预设或用户显式开启。

## 信号位置

```mermaid
flowchart LR
    A[原始输入] --> I[Input Gain]
    A --> DA[干声延迟对齐]
    I --> E[预加重与频率激励]
    E --> D[压缩与瞬态状态]
    D --> M[磁滞与记忆]
    E --> R[串联或并联选路]
    M --> R
    R --> H[解析 FIR 与倍频采样]
    H --> O[H1–H10 与逐阶频响]
    H --> IM[跨带互调]
    O --> S[湿声合成]
    IM --> S
    S --> F[局部反馈与湿声曲线]
    F --> B[重建与主湿声对齐]
    I --> Q[内生次谐波]
    Q --> W[湿声汇合]
    B --> W
    R --> PA[并联旁支对齐]
    PA --> W
    W --> P[去加重与 Post EQ]
    P --> MX[干湿混合与 Output Gain]
    DA --> MX
    MX --> G[最终峰值保护]
    G --> OUT[输出或监视]
```

串联和反馈模式使用经过状态处理的输入生成谐波。并联模式将预加重后的输入送入主湿声，将状态处理结果经独立延迟送入旁支。去加重在湿声汇合后按逆序补偿预加重，每个混合支路在汇合前到达同一宿主时间基准。

内部状态对其他模块的控制采用单向连接。Sag 到软拐点、记忆到 H2–H10 幅相在主湿声作用点对齐。新增状态连接使用前一采样帧或已对齐的状态，明确输入、目标、限幅和初始值。局部反馈在过采样域内更新自身状态。

## 功能位置与交付清单

| 控制区 | 实际作用点 | 原文功能与验证 |
|---|---|---|
| Input | 输入增益、预加重、频率选择性激励 | 四段 Bell / Shelf，独立低通或高通，频率选择性 Drive |
| Harmonics | 解析生成器与各阶 Wet 支路 | H1–H10 独立幅相、H1 静音、Master、逐阶输出 EQ 与非线性激励阈值 |
| Saturation | 主湿声和局部反馈后的传递函数 | Tanh、Cubic、Sine、Hard、自定义有界三次曲线，正负半波各设中点。其后是 RC2 的软／硬削波 |
| Dynamics | 状态处理入口 | 动态压缩、Attack/Release、Sag、Bias、分频检测、节目信号相关释放与瞬态饱和 |
| Memory | 动态之后，独立持有每通道历史 | 复合 Play（Prandtl–Ishlinskii）、Stop、离散 Preisach 继电器阵列与归一化 Jiles–Atherton，可调速率、宽度、矫顽力与场偏置 |
| Interaction | 主湿声并联相加的互调项 | 和频、差频与三阶交叉项，独立 Bell 可增强或衰减生成支路的目标频率 |
| Subharmonics | 输入增益后的独立并联状态 | 二、三、四、八分频，固定频率的内生振荡。八分频使用三级参数振荡器 |
| Topology | 串联、延迟对齐并联、局部反馈、状态连接 | 各状态边由独立参数控制，可以归零做消融。局部反馈限制在主湿声域 |
| Output | 湿声去加重、Post EQ、干湿混合、Output Gain、峰值保护 | 独立干湿、增益联动、质量策略、监视及延迟。最终峰值保护的额外 PDC 为 48 个样本 |
| Measurement Lab | 离线 | 复谱、THD、TSHD、IMD、分段帧、扫描与公开渲染。Poincaré 截面、周期分类和有限时间指数用于记录动力学与筛选待复测的区域 |

从 Visage 或 JUCE 主界面按 **DSP LAB** 打开。面板先按主湿声顺序排列 Input → Dynamics → Memory → Harmonics → Interaction → Saturation，再列独立的 Subharmonics、管理连接的 Topology 和最终 Output。分区标题说明信号位置，控制项直接绑定宿主参数。主窗口保留输入和输出增益。跨模块连接集中在 Topology，局部 Drive、Depth 或 Mix 显示在所属模块。

## 状态连接

| 来源 | 目标 | 时序与范围 |
|---|---|---|
| 慢包络 Sag | 软拐点 | 本帧更新后随解析路径对齐，移动两侧削波拐点 |
| 慢包络 Sag | 高频激励 | 前一帧状态在输入侧调整高频 Drive。连接深度可正可负 |
| 磁滞 | H2–H10 的幅相 | 本帧记忆随主路对齐，最大幅度缩放范围 0.5–1.5 |
| 磁滞 | 动态压缩阈值 | 使用前一帧磁滞值，阈值偏移限制在 ±12 dB |
| 磁滞 | 次谐波激励深度 | 使用前一帧磁滞值，深度缩放范围 0.4–1.6，振荡器再按自身上限限制 |
| 次谐波 | 跨带互调量 | 读取对齐的次谐波返回信号，互调增益倍数限制在 0.25–1.75 |
| 快慢包络差 | 磁滞速率 | 在本帧动态更新后改变记忆的步长，步长保持在 0–1 |
| Peak、RMS、Crest | H2–H10 幅度、Saturation 工作点 | 读取预整形和频率驱动后的输入，动态驱动在解析 FIR 和插值到达非线性核的时刻生效 |
| 慢能量包络、瞬态 Onset、磁滞状态 | 各阶 Phase | 依据源和相位分布选择，使用延迟对齐后的状态。旧的 Memory to Phase 保留 Legacy Uniform 行为 |

## 0.3 开发首批控件

- **Harmonics → Phase relationships**。Absolute 沿用各阶绝对相位。Fundamental-relative 用 H1 定义参考，H2–H10 的相位为 `k × H1 + Trim + Slope × (k−1) + Curvature × (k−1)² + OddEven × (−1)^k`。Slope、Curvature 和 Odd/Even 作用于 Relative 参考。单阶幅度独立平滑。静态相位以 10 ms 圆周短弧转向目标，正负 180° 等价，精确半圈统一沿正方向。相位步进仅在目标发生变化时计算三角函数。
- **Phase Modulation**。Legacy Uniform 对 H2–H10 加相同偏移，Coherent 按阶次成比例旋转，包括 H1，Order Weighted 使用 `1 + Tilt × (k−1)/9`。Topology 选择 Memory、Dynamics 或 Off，并设置独立的 Transient to Phase。Dynamics 源读取慢能量状态。瞬态边读取快慢能量差。合成的基准偏移限于 ±45°，经过 10 ms 时间常数平滑后按阶次分配。高阶旋转从宿主采样率生成，过采样内核不重复调用三角函数。
- **Dynamics → Detector and input sensitivity**。Peak Attack/Release 跟随预处理后绝对幅值。RMS 复用现有快能量跟随器，沿用 Dynamics Attack/Release 和 Program Release。Attack 与 Release 相同时得到校准的指数加权 RMS。不同时间常数时，显示和响应按该跟随器的包络定义。两条检测路径共享高频加权和 Stereo Link。Link 取左右瞬时能量的较大值，再更新包络。启用 Dynamics 后，Legacy Energy 和 RMS 的压缩电平使用快能量，Peak 使用峰值电平，Hybrid 在 dB 域等权取两条检测路径。模式变化以 10 ms 时间常数过渡。
- **Input Sensitivity**。Peak 模式启用 Peak 权重，RMS 模式启用 RMS 权重，Hybrid 启用两组。三种模式均可使用 Crest，基准为 3.01 dB，静音附近逐步归零。Sensitivity Reference 同时定义 Peak 和 RMS 的参考 dBFS，Sensitivity Range 控制正负驱动的范围。Saturation 的 Sensitivity Target 选择 Harmonic Generator、Saturation 或 Both。发生在单位圆保护之后的系数调制继续响应已有归一化保护的高电平信号。该调制作用于 H2–H10 系数，Saturation 工作点作用于合成湿声。Harmonics 的 Order Sensitivity Tilt/Curvature 仅塑造 H2–H10 权重，权重的下限为零，逐阶驱动也受 Sensitivity Range 约束。

默认 Absolute、Legacy Energy、零敏感度和零相位调制深度。旧预设缺失的新字段按参数默认值恢复。旧参数的稳态含义保持一致。实时相位自动化使用新的圆周插值，原先直线插值产生的幅度下陷已消除。

独立参考实验 `HC_PHASE_PEAK_RMS_20261129_01` 使用 `Tests/hc_phase_reference.py` 生成可冻结的 `Tests/hc_phase_reference.h`。参考夹具包含五条相位弧、H1–H10 分布和四段检测器电平轨迹。C++ 使用宿主处理入口检查渲染、绝对与相对相位、检测校准、目标路由、旧预设、分块一致性与有效过采样切换。`HarmonicControlOrders` 的 Release 测试日志记录 44.1／48／96／192 kHz、单／双声道、float／double、固定／变化块长下的合成路径耗时。

独立的 Peak/RMS → Sag 与 Memory、进一步的 Interaction/Subharmonics 动态激励、完整等响听评及发布验收属于后续阶段。

质量默认固定 8×。Automatic 在 88.2／96 kHz 用 4×，在 176.4／192 kHz 用 2×，较低采样率用 8×。这些 FIR 路线用内部延迟补齐原时间基准。切换倍率会重启过采样支路。超声输入或极高阶的混叠研究可用固定 8×。

八分频的共振范围为 20–125 Hz。80 Hz 共振预设用 640 Hz 持续正弦激励。各次谐波模式都有起振阈值、有限捕获带和随共振频率变化的停音衰减。等幅的近频激励可能发生竞争。

## 监视约定

- Output 返回最终输出。Full Delta 从最终输出减去经过同样延迟的原始输入。
- Nonlinear Delta 监听生成支路。Terminal Clip Delta 监听主湿声的削波增量。Gain Modulation Delta 监听动态乘法增益增量。启用最终保护时，这三个组件监视增加相同延迟。
- Bypass 保持同样的报告延迟，直接输出对齐后的原始输入。
- 原有独立 RMS Color 模式继续使用自己的处理、状态和参数。

48 kHz 下，十阶路径的基本 PDC 为 1617 个样本，启用最终峰值保护后为 1665 个样本。峰值保护在旁路及组件监视中提供等长的延迟。Dry、Wet、Post EQ、Output Gain 都在最终保护之前。
