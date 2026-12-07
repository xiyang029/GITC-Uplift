# XeFG 离线对比与内核来源，2026-12-07

## 结论

使用用户提供的实际 XeFG/XeLL DLL，在 RTX 5070 Ti 上完成了 XeFG 的初始化、输入捕获、完整模型生成、输出复制与读回。不是仅测一个卷积。

- 普通全图输入：清理前后保存的输出逐字节相同，2x、6x 都如此。
- atlas 有效区域输入：旧生成器忽略相同尺寸深度/运动纹理上的有效区域，新生成器的输出恢复到与正确全图输入相同；合成场景的画质修复得到验证。
- GPU 耗时：多轮测试有明显波动，不能确认稳定提速。2x 的新版中位数更慢，6x 的差距很小。此前约 61.5% 的数字只属于单独复制微基准，不代表完整 XeFG。
- 生成帧数量：两版一样完成全部请求，不代表游戏实际呈现 FPS 增长。
- 没有执行游戏、呈现、Reflex/XeLL 标记与睡眠控制，未测输入到显示的延迟。也未建立原生 NVIDIA DLSS-G 的生成对照。

## 二进制身份

| 文件 | FileVersion | SHA-256 | 本次用途 |
| --- | --- | --- | --- |
| C:/Optiscaler/libxess_fg.dll | 1.3.1.78 | EC5E0C65E075570C6EDE72618BB666D0BE0C2E10B2EA9762C0FE8CB8E375AB27 | 实际模型执行 |
| C:/Optiscaler/libxell.dll | 1.3.2.10 | D2030DCD694FDA8F2EC7E044B13E6DB8F0B56D4BA9113A5EFAD334E3F3DED8C7 | 生成器的模型发布/帧数解锁所需配套 DLL；未测低延迟调度 |
| C:/Optiscaler/nvngx_dlssg.dll | 310.9.16.0 | 8D59D49B36410DD6B62FEF2503A5871D347415BD85D943FA0848563A95DD50C7 | 只核对身份；未执行其生成或呈现 |

测试程序使用经过 SHA-256 比对的 XeFG/XeLL 副本，放在 build/release 下，遵循生产生成器的加载方式。没有改写用户 DLL 或重新部署游戏插件。

最终 release 构建与 CUDA/native NR 回归均通过，包含调用者命令列表接管、CUDA dispatch 替换、DP4A 回退、atlas 区域、历史与 HUD-less 别名转换检查；git diff --check 通过。构建和回归日志分别为 build/xmx-pipeline-final-build.log 与 build/xmx-pipeline-regression.log。

## 测试方法

工具为 tools/xmx_pipeline_benchmark.cpp，生产版本包含当前 src/xmx/generator.hpp；对照版本包含上一轮清理前保存在 build/xmx-module-baseline 的生成器与 policy 快照。为避免重复枚举类型，对照头只把 policy include 改为快照的绝对路径。两者使用相同的当前 host/model/CUDA 路由、同一 DLL、模型与已验证内核，比较重点是生成器的捕获、输入、复制及执行流程，不是两个完整旧/新插件的黑盒比较。

输入为确定性的移动棋盘前景、静态渐变背景、深度与运动矢量。输出 1920×1080 RGBA8，正常场景的深度/运动也为 1920×1080；atlas 场景将有效区域放入 2048×1152 分配，原点 (64,36)，有效大小仍为 1920×1080。

每进程 40 对帧，前 8 对预热，其后统计 32 对；每场景每版本启动 3 次独立进程，并交替执行顺序。D3D12 调试层关闭，实际 CUDA launch 非零，fallback 均为零。GPU 时间戳包括输入捕获、XeFG Execute 和本对请求的输出复制；排除输入上传、图像读回、磁盘写入与 DLL/上下文初始化。每对帧使用 fence 等待完成后读时间戳，统计全部请求的生成帧。

CPU 合成输入、逐对提交和同步等待不等同于游戏队列负载，没有锁定 GPU 时钟。各轮 GPU 均值的范围明显重叠，因此这些数据不能证明稳定的整体性能改善，也不能把耗时倒数称为游戏 FPS。

## GPU 结果

数值为“3 次进程各自的 32 对帧均值，再取中位数”，括号为 3 次均值的最小/最大值。单位为 ms/真实帧对，包含该对要求的所有生成帧。

| 场景 | 清理前生成器 | 当前生成器 | 每次统计的生成帧数：前/后 |
| --- | --- | --- | --- |
| 全图，2x | 0.704（0.687–0.843） | 0.805（0.677–0.860） | 32 / 32 |
| atlas，2x | 0.742（0.737–0.979） | 0.856（0.712–0.977） | 32 / 32 |
| 全图，6x | 3.061（2.703–3.105） | 3.027（2.912–3.203） | 160 / 160 |

三轮所有统计帧均为新生成，额外的真实帧重复数为零。2x 每进程含预热共 819 次 CUDA launch，6x 为 2964 次，所有版本 fallback 为零。

## 图像结果

保存每个进程最后一对帧的最后一张生成图，与合成场景对应时刻的解析参考图逐像素比较。RGB 8 位数值域计算，不是感知评分，且不能代表复杂游戏、HDR、HUD、透明物体或所有遮挡类型。这里只用 2x 指标判断 atlas 修复，不据此给 2x 与 6x 模型画质排名。

| 1080p 2x 场景 | RGB 平均绝对误差（0–255） | PSNR |
| --- | --- | --- |
| 普通全图，前/后相同 | 0.0004274 | 77.8404 dB |
| atlas，清理前 | 0.3065723 | 34.2828 dB |
| atlas，当前 | 0.0004274 | 77.8404 dB |

普通全图在 2x 与 6x 下的前后对比，变化的 RGB 通道数均为 0。atlas 的前后对比有 188865 个通道变化，新版与正确全图输出逐字节相同。测试只证明修复在该构造场景有效。

原始数据与图像在 build/xmx-pipeline，汇总为 summary.json；640×360 的预览为 atlas-comparison.png。每轮目录中保存 metrics.json、generated.ppm、reference.ppm；旁边的同名 .log 保留实际加载路径与 CUDA 日志。

## 复现

```powershell
# 在已配置 Visual Studio 编译环境中
cmake --build C:/GITC-Uplift/build/release --target uplift_xmx_pipeline_benchmark
& C:/GITC-Uplift/build/release/uplift_xmx_pipeline_benchmark.exe C:/Optiscaler C:/GITC-Uplift/build/xmx-pipeline/recheck 1920 1080 1 1
```

最后四个参数是输出宽、高、生成帧数（1 表示 2x，5 表示 6x）、是否使用 atlas。工具仅供本地测试，不加入默认 release 构建。比较旧版时用 CMake 的 UPLIFT_XMX_BASELINE_HEADER 指定本地旧生成器头，并构建 uplift_xmx_pipeline_baseline；旧头必须配套自己的 policy，不能混用两版枚举。快照不是仓库依赖，重新 checkout 后需要自行准备。

## prepare_xemfg_inputs.py 的作用与删除条件

以下记录这轮对比使用的 v1.6.0 基线。当前构建已改为获取最新稳定版并验证匹配源码的调用约定，见 [最新输入说明](xmx-input-upgrade-20261207.md)。

它是构建工具，不是游戏运行时模块。这轮对比时 tools/fetch_deps.cmd 获取固定的 dashdogy/MFG-Unlocker v1.6.0 包；脚本读取其中 MFGUnlocker.dll 的 PE RCDATA 资源，不加载或执行该 DLL，然后：

1. 校验整个 DLL 的 SHA-256 为 161b9e1245a3736dc462ee83f4ad51e6125d8e7e73ce3eedde89d2eed60c69fa。
2. 按固定清单提取 54 个 DXIL 程序、7 个替换 shader、1 个含 16 个内核符号的 CUDA fatbin。
3. 生成 embedded_*.generated.h 与 .rc，让这些资源编进 addon。
4. 写出 input-provenance.json。运行时读取资源还会再次校验其大小和哈希。

已经构建的 addon 不需要该 Python 文件；干净构建仍需要它。直接删除会破坏 CMake 的生成步骤。若要移除这项外部包依赖，需要替换完整资源获取/生成流程，包含 DXIL 程序、shader 编译、CUDA fatbin 和校验；仅删除脚本或仅重新编译 .cu 不足以完成迁移。本轮保留脚本。

该轮 release 实际嵌入的 CUDA fatbin SHA-256 是 2ffae52e7878ae7e374ff953b864204f079c3199dc904b2ce7ecf8b37ee130f7，来源为该 v1.6.0 发布 DLL。后续验证的 v1.7.3 资源仍包含同一 fatbin。模型权重来自用户的 Intel libxess_fg.dll。src/xmx/vendor/cuda/xefg_cuda_layers.cu 与 generate_cuda_layers.py 是本地源码/离线重建入口，正常 release 不调用 nvcc 编译它们。

## 前几轮项目来源汇总

截至 2026-12-07，直接相关的项目如下；“有源码”不代表 Intel/NVIDIA 的原始模型与内核也已开源。

| 项目 | 本地采用或参考的部分 | 定位 |
| --- | --- | --- |
| mavismmg/MFGAdaUnlock-RenoDx | 生成器、DLSS-G 内执行 XeFG 的衔接与输入策略；本地有既定移植基线，不自动跟随上游最新功能 | 桥接/调度实现来源。上游已将 XMX 名称改为 XeMFG DLSS-G，区别在生成与呈现分别由谁负责。 |
| dashdogy/MFG-Unlocker | 多帧模型移植、程序资源、CUDA 路由/卷积实现；该轮基线为 v1.6.0，当前构建跟随最新稳定版 | 当前随包内核二进制的直接来源；模型本体仍来自 Intel DLL。 |
| realdody/dlssg-to-xefg-xmx | Execute 调用者列表接管与已知包装层支持，参考提交 7d9c0db6476613cfc40b0c96e7a25a708e66fd84 | 对修复“识别了 PSO 却没有 launch”有直接借鉴价值。其 README 同样说明从固定 MFG-Unlocker 发布包提取 fatbin。 |
| sdli1995/dlssg_for_sm86 | 本地未采用其二进制或内核 | 另外一套 DLSS-G 包装/后端/内核部署。公开树本次检查未找到 CUDA/XeFG 内核源码，不是可直接替换本项目的源码内核供应方。 |
| intel/xess | SDK 头文件与用户提供的官方 XeFG/XeLL DLL | 官方接口/运行时及模型来源；不是本地 CUDA 卷积移植的来源。 |

sdli1995/dlssg_for_sm86 本次公开树提交为 cb1d61005d26d69d525da5f8d639ec9157a28d5c，包含 dlssg_sm86/backend/sm86_backend.dll 与 dlssg_sm86/xefg/xefg_kernels.dll。README 明确宣称 XeSS-FG 使用 model 15 与自研 CUDA Tensor Core 后端，并有 RTX 50 优化；不能把它描述成只有 DP4A。其通知把 xe_graph.inc 与 xe_graph15.inc 标为 private，并说明资源 DLL 混合了 Intel 的 XeSS-FG 资产与 MFG-Unlocker 1.6.0 的 model 15 程序。其中 Intel 资产与 port 程序的许可来源不同，不能笼统说整个 DLL 都由 host glue 的 MIT 许可覆盖或全部排除。本次公开主树没找到 CUDA 内核与 runner 的可移植源码；这不是对其他未检查分支或未来发布的断言。

当前路由期待的是 NvAPI_LaunchCubinShader 可加载的 fatbin、16 个固定内核符号、104 字节 XefgCudaParams 以及逐层 hash/descriptor 布局。对方提供的是整套 backend DLL 与 kernel DLL，没有找到公开的兼容入口或等价约定。因此不能把 xefg_kernels.dll 重命名为 .fatbin 或复制到当前模块就替换成功。可以另做整后端适配实验，但那涉及入口、模型布局、输入输出、状态、调度和许可来源的重新核对，且没有证据表明它在本机比当前 Tensor Core 路径更快或画质更好。本轮没有替换它。

核对依据为各仓库 README、源码树/构建脚本与来源通知：

- github.com/mavismmg/MFGAdaUnlock-RenoDx
- github.com/dashdogy/MFG-Unlocker
- github.com/realdody/dlssg-to-xefg-xmx
- github.com/sdli1995/dlssg_for_sm86（含 THIRD_PARTY_NOTICES.txt）
- github.com/intel/xess
