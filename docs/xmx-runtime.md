# XMX：运行路径、输入参数与清理记录

更新日期：2026-12-07。本文描述本仓库当前实现，不把官方 DLSS-G 的全部接口当成 XMX 已支持的功能。

## 几个硬件术语

| 名称 | 含义 | 当前 XMX 的对应实现 |
| --- | --- | --- |
| CUDA 卷积调用 | 提交计算神经网络卷积的 CUDA 内核。CUDA 是编程/执行体系，使用 CUDA 不保证使用 Tensor Core。 | 识别 XeFG 的特定卷积 PSO，将对应 Dispatch 替换为 NVAPI LaunchCubinShader；仍在原 D3D12 命令列表中执行。 |
| Tensor Core 路径 | 使用专门的矩阵乘加硬件，把卷积里的大量乘加组合为矩阵运算。 | CUDA 内核中的 INT8 mma.sync，INT32 累加；数据打包、寻址、激活和搬运仍需要普通运算与内存访问。 |
| DP4A 回退 | 对四对打包的 8 位整数做乘加，累加到 32 位整数的点积指令路径。属于 GPU 整数计算，不是 CPU 回退。 | 拦截条件不满足或 CUDA 提交失败时，保留原 DXIL Dispatch。不同 shader 的具体指令由驱动编译决定，不是整个 XeFG 都只有 DP4A。 |
| ALU | 算术逻辑单元，执行加减乘、比较、位运算等普通运算。 | 处理地址、索引、量化、激活和非矩阵运算等。 |
| TMU | 纹理单元，处理纹理寻址、读取、采样/过滤等。整数读取也可以使用纹理通路。 | CUDA 卷积用 tex 指令读取输入与权重；读取不等于进行了纹理过滤。 |

Tensor Core 是张量/矩阵运算加速硬件，但不能把“整个 XeFG”“所有 CUDA 运算”和“Tensor Core”划等号。本实现保持原卷积计算语义，Tensor Core 本身不会自动提高画质。运动矢量、深度、有效区域、历史和 HUD 输入是否正确，才是这里的画质修复重点。

源码依据：src/xmx/vendor/cuda/xefg_cuda_layers.cu 的 Mma32/Mma16、Fetch2D/Fetch1D，以及 cuda_route.cpp 的 Launch/HookDispatch。

## 当前读取的 DLSS-G 参数

以下省略所有键名的 DLSSG. 前缀。资源均为 ID3D12Resource*。

| 参数 | 必需性及缺省行为 | 用途 |
| --- | --- | --- |
| Backbuffer | 必需 | 当前真实颜色帧；模块保留前后两帧副本。 |
| Depth | 必需 | 深度/遮挡判断。 |
| MVecs | 必需 | 运动矢量/重投影。 |
| OutputInterpolated | 必需 | 写回生成帧，或失败时写回真实帧。 |
| OutputReal | 可选 | 第一张生成帧的 Evaluate 中复制真实帧输出。 |
| HUDLess | 可选 | HUD 分离；与 Backbuffer 相同的资源共享捕获副本。 |
| DepthInverted | int，缺省 0 | 深度方向，影响初始化标志。 |
| MvecJittered | int，缺省 0 | 运动矢量是否包含抖动，影响初始化标志。 |
| MvecScaleX / MvecScaleY | float，各缺省 1 | 将游戏的运动矢量缩放到 XeFG 使用的尺度。 |
| JitterOffsetX / JitterOffsetY | float，各缺省 0 | 帧抖动偏移。 |
| Reset | unsigned，缺省 0 | 清空历史；该帧不跨重置点插帧。 |
| CameraViewToClip | void*，可选 | 复制 16 个 float 的投影矩阵；缺失时矩阵保持零初始化。 |
| MultiFrameCount | unsigned，缺省 1，至少 1 | 要求生成的帧数，倍率为它加 1；再受实际模型容量限制。 |
| MultiFrameIndex | unsigned，缺省 1 | 当前请求第几张生成帧，限制在本对帧的有效范围内。 |
| DepthSubrectBaseX/Y、DepthSubrectWidth/Height | unsigned，缺省 0 | 深度有效区域及其纹理内原点。 |
| MVecsSubrectBaseX/Y、MVecsSubrectWidth/Height | unsigned，缺省 0 | 运动矢量有效区域及其纹理内原点。 |

缺失、零尺寸或越界的深度/运动区域按整张纹理处理。两者都没有有效区域声明时，只允许对约 1% 以内的尺寸舍入差异取公共大小；不会把明显不同的图像任意裁成相同尺寸。相同分配尺寸也会处理有效区域声明。

当前**不读取** DLSS-SR 的曝光、法线、粗糙度、反照率、DLSS 模型权重，也不要求 DLSS-G 提供已算好的光流。XeFG 自己执行网络及光流工作。

当前还没有处理 InputBackbuffer、HUDLess、OutputReal、OutputInterpolated 的子区域键；颜色与输出按完整纹理复制。CameraPos、CameraRight/Up/Fwd、CameraNear/Far 等也没有读取或据此构造 view matrix，私有 FrameData.view 与 renderTimeMs 保持零初始化。这是当前适配范围，不能理解为这些信息对所有游戏都没有价值。JitterStrip 的兼容策略仍保留：多帧模型可去掉其拒绝的 jittered-motion 初始化标志，它不是新的运动矢量去抖算法。

私有 InitParams / FrameData / ExecuteParams 中的 ui、view、保留位和堆参数即使目前未赋非零值，也属于二进制 ABI；必须保留尺寸、偏移和零初始化。

参数源码：src/xmx/generator.hpp 的 Generate、Prepare、CaptureInputs、RawArea。SDK 键定义位于 third_party/_deps/dlss/include/nvsdk_ngx_defs_dlssg.h；XeFG 帧常量定义位于 third_party/_deps/xess/inc/xess_fg/xefg_swapchain.h。

## 本次修改

- 删除 port/port_support.h；两个 port 自己包含依赖并直接使用现有日志接口，消除全局类型别名和日志转发。
- 删除从未注册的 EntryRedirectFilter、HostReplaced 及相关不可达分支；保留原本生效的完整指令见证校验。
- 删除未使用的 implementationChain、chainQueue、chainNative、chainPresenter、Layout.family、Family.name 与 Fields 包装，只保留实际修改的 overrideCount；生成的指令见证字节和绑定数据保持一致。
- 删除 Assets/ShaderAssets 的公开转发方法、ShaderPort.base 持久字段和空的 Unlock 对象；解锁改为直接 Apply，保留失败回滚。
- 删除 ModelPort/ShaderPort 中在构造完成后始终为真的 active 标志；ModelPort 的恢复逻辑直接放入析构函数，保留部分应用失败时的回滚。目录恰有三项且逐项验证为模型 15/18/17，删除其后不可能命中的模型 16 检查。
- 合并 shader 替换的分配、边界检查与写入；合并程序和 shader 的资源文件/表生成，保留全部资源编号、逻辑名称、哈希和内容；下载 ZIP 改为直接读取内存，删除临时文件往返。Evaluate 复用同一次时钟读取。
- 所有复制统一走 CopyBatch，删除重复的逐张 Copy/Barrier 实现及重复的源/目标存储。相依复制先 Flush，保证写后读与读后写的顺序；同资源复制直接跳过。
- 复制兼容性检查包含维度、mip、数组与采样参数；不再仅凭宽高和格式就调用 CopyResource。失败不再虚报输出已写入。
- 提取 CaptureInputs，修复等尺寸纹理的有效子区域丢失、HUD-less 共享转独立时的别名覆盖；深度/运动区域或格式变化时跳过一对历史。
- 对可裁剪的单 mip、单层、非 MSAA、非深度模板纹理，只复制有效深度/运动区域，保留原 atlas 坐标；深度模板等受限资源仍整张复制。没有有效子区域的游戏不获得这项带宽节省。
- 参数形状诊断改为每对真实帧一次，删除可能因资源地址复用而返回旧描述的裸指针缓存；复用已有上下文时刷新命令列表快路径。

保留 cuda/xefg_cuda_layers.cu、generate_cuda_layers.py、port/*.hlsl：它们是实际二进制内核的源码及离线重建材料，并非无用业务代码。普通 release 构建检查 MFG-Unlocker 的最新稳定版，从校验后的 DLL 静态提取 fatbin/DXIL，不会因修改这些源码就自动重新编译内核。CUDA/DP4A 两条运行路径、包装层解包、驱动拒绝处理及其他支持的运行时布局均保留。获取方式与版本记录见 [最新输入说明](xmx-input-upgrade-20261207.md)。

## 38 个文件 diff 复核，2026-12-07

- 修复 Init 失败后仍保留非空上下文的问题：尺寸切换失败再切回旧尺寸时，同列表快速复用曾错误返回成功。现在失效上下文与列表缓存都会清空；新增工厂/Init 桩回归，修复前可复现失败，修复后验证重新初始化与拒绝缓存。
- 修复 CUDA 首次故障原因可能被后续异常码覆盖的问题：SEH 异常码改为线程本地，首次调用位置与异常码一起原子发布。回归用不同的后续异常验证首次诊断保持不变。
- 加强更新兼容校验：除层表与参数外，比较 Layer 字段顺序、Family 枚举和派发/网格计算函数体，防止仅层表相同就接受已变化的启动约定。新增检查在修复前失败，修复后及实际缓存 v1.7.3 校验通过。
- 修复离线基准将模型容量以外的缓存重复帧算作新生成帧的问题；修复 warmup + 1 无符号溢出可绕过样本数检查的问题，UINT_MAX 输入现在立即拒绝。
- 合并程序与替换 shader 的 DXBC 容器读取/校验，非候选大小的原生 shader 不再复制并计算哈希；对应空数据分支随之删除。修正旧基准文档将 v1.6.0 基线描述为当前构建的过期文字。未发现可再删除的独立死文件，保留累计已删除的三个头文件、ABI 布局、回退分支与离线重建材料。

Release 无编译警告；12 项 Python 测试、CUDA/DP4A 与 native NR 回归、真实 NVAPI 卷积、实际 XeFG/XeLL 只读布局检查通过。所有指令见证数组和绑定不变，63 项嵌入资源与表不变。1080p 普通/atlas 的 2x、6x 四个场景共 12 张最终生成图与复核前逐字节相同，每场景分别完成 64 或 320 张生成帧，重复帧与 CUDA 回退均为 0。记录在 build/xmx-diff-review/；不据此宣称游戏 FPS 或端到端延迟提升。

## 验证与耗时

- Release 构建；uplift_xmx_cuda_regression；uplift_native_nr_regression。新增 GPU 像素检查覆盖复制依赖顺序、共享源、自复制、区域坐标及 HUD-less 别名切换；新增布局/历史与复制兼容性检查。
- RTX 5070 Ti：真实 NVAPI、包装层 heap/list 和随包 9481d452 INT8 Tensor Core 内核通过 1024 字节标量卷积结果对照。它不等同于完整模型或整场游戏的画质验证。
- 2026-12-07 冗余清理后：11 项输入提取测试、CUDA/DP4A 与 native NR 回归通过；63 项嵌入资源的编号、名称、哈希和大小不变。1920×1080 普通/atlas 输入各跑 2x、6x（128 对、64 对预热），12 张最终生成帧与清理前逐字节一致，CUDA 回退与重复帧均为 0。记录位于 build/xmx-diff-cleanup/validation/summary.json；此项验证不证明游戏帧率或延迟改善。
- 只读加载 C:/Optiscaler 中的实际 XeFG/XeLL，校验精简后的布局发现与完整指令见证，不安装补丁。
- 同一 GPU 队列、有 fence 等待的复制微基准：2560×1440 RG32F 整张复制的中位数约 29.38 μs，复制其中 1920×1080 区域约 11.31 μs。每样本 32 次复制，预热后 6 组样本并交替测量顺序，差约 61.5%。仅反映这个合成复制场景，不是完整 XeFG 加速比例。

复现命令：

```powershell
& C:/GITC-Uplift/build.cmd release
& C:/GITC-Uplift/build/run-cuda-regression.cmd
& C:/GITC-Uplift/build/release/uplift_native_nr_regression.exe --xmx-copy-bench
& C:/GITC-Uplift/build/release/uplift_native_nr_regression.exe --xmx-layout C:/Optiscaler/libxess_fg.dll C:/Optiscaler/libxell.dll
& C:/GITC-Uplift/build/release/uplift_xmx_cuda_regression.exe --driver C:/GITC-Uplift/build/release/xmx-inputs/xefg_cuda_layers.fatbin
```

游戏日志仍用 cuda_first_launch、持续增长的 launch 计数和 fallback 计数确认实际卷积接管；gpu pair 为完整生成工作的参考耗时。游戏内时间戳读取与资源退休仍按帧龄估计完成状态，未增加队列 fence，因此日志数据不具备微基准同样的同步验证条件。
