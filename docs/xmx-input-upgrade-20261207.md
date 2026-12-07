# XeMFG 最新输入获取，2026-12-07

已通过 GitHub 官方 releases/latest 和发布列表核实：最新稳定版是 MFG-Unlocker v1.7.3，发布于 2026-12-03。对应源码提交为 753953773d4925bece82f92f191d0747b9973105。

## 这次更新的实际内容

依赖 DLL 已从 v1.6.0 更新为 v1.7.3。v1.7.3 的 DLL SHA-256 为 ae31d1d40ad47c017e7a61c94b40ee828475ebc544bf4a84711c70b7fa46db7c。fatbin 的 SHA-256 仍为 2ffae52e7878ae7e374ff953b864204f079c3199dc904b2ce7ecf8b37ee130f7，与原来的 fatbin 完全相同。上游生成脚本中的 54 个程序清单及七个替换 shader 的校验值也没有改变。

因此，v1.7.3 是上游插件版本，不是新的卷积内核版本。采用它的资源并不会自动获得上游插件全部功能，也没有由此升级神经网络、模型权重或画质算法。

## 默认行为

- tools/prepare_xemfg_inputs.py 不指定 --asi 时查询 GitHub 最新稳定版；build.cmd release 通过 fetch_deps.cmd 做相同检查。缓存中已有 DLL 也会查询，不再跳过更新。
- ZIP 校验同时对照 GitHub asset digest 和发布的 SHA256SUMS.txt，DLL 对照发布校验值。取得对应提交的源码文件，只解析字面量和接口声明，不运行上游 Python 或 DLL。
- manifest、shader 和 fatbin 的预期摘要来自本次发布源码；删除了本地锁定 v1.6.0 DLL 和旧 fatbin 摘要的获取逻辑。
- 比较本地与上游的参数布局、内核索引、17 层映射、常量掩码和派发几何；复核后也比较 Layer 字段顺序、Family 枚举、DispatchShapeOk/FillLaunch 函数体。未来发布若更改调用约定，会明确报错，要求适配 host；不会静默使用旧包，也不会跳过兼容验证。
- 每次使用缓存都复核 DLL 和源码摘要。网络失败会报错；显式离线模式才复用缓存，不宣称缓存一定最新。
- 依赖目录的 release-info.json 与构建目录的 xmx-inputs/input-provenance.json 记录实际版本、提交、来源和摘要。资源更新会显式触发相关 C++ 消费者重编译，避免本机中文 MSVC 包含信息导致 Ninja 漏更新。
- 游戏启动日志增加 XeMFG payload v1.7.3 和 CUDA fatbin SHA-256；游戏运行过程中不查询或下载更新。

在线获取并提取：

```powershell
python tools/prepare_xemfg_inputs.py --output build/release/xmx-inputs
```

只更新依赖缓存：

```powershell
python tools/prepare_xemfg_inputs.py --fetch-only
```

离线构建已获取的版本：

```powershell
$env:UPLIFT_XEMFG_OFFLINE = '1'
& C:/GITC-Uplift/build.cmd release
Remove-Item Env:UPLIFT_XEMFG_OFFLINE
```

显式传入 --asi 路径时，在相邻 release-info.json 和 source/ 的见证下提取，不联网。普通构建使用此方式读取刚经过 fetch_deps.cmd 检查的缓存，避免一次构建重复下载。

## 上游画面、帧数和延迟改动的适用范围

参考了 v1.7.3 发布说明和源码中的 cuda_route.cpp、ngx_provider_policy.h、port/shader_port.h、latency_pacing.h。

ReShade 下保持 CUDA 的问题属于 PSO/命令列表接管；本项目已经有调用者列表采用、PSO 来源识别、原生 heap/list 转换及实际启动验证。此次继续保留这些修复和 DP4A 回退。上游 follow 模式帧数传递修复也不靠换 fatbin 生效；本项目直接读 DLSSG.MultiFrameCount/MultiFrameIndex，并通过 6x 完整生成测试验证。

上游降低未开启插帧时的队列延迟，以及把 Present 等待移动到读取输入前的 pacing，作用于 XeFG 自己持有交换链的路径。当前模式在 NGX Evaluate 内生成，NGX 持有呈现；generator 没有调用 SetMaximumFrameLatency、没有自己的 Present/Sleep 控制器。这次没有往此处加入上游交换链控制器。

上游 AMD 保留两层 Intel shader 的优化针对 RX 7800 XT 的 DXIL 路径，不是本机 RTX 5070 Ti 的 Tensor Core 加速。七个编译 shader 和 CUDA 内核摘要相同，未发现可通过这次资源更新获得的新画质算法。

## 验证结果

- 11 项 Python 回归通过：已有旧缓存仍升级、最新查询、缓存不重写、损坏下载保护、损坏缓存修复、明确离线行为、源码只读、调用约定变化拒绝、真实发布资源验证等。
- Release 构建、CUDA 接管/DP4A 回退回归、原生 NR/XMX 回归通过。
- RTX 5070 Ti 真实 NVAPI INT8 Tensor Core 卷积的全部 1024 输出字节与标量参考一致。
- 使用 C:/Optiscaler 的 libxess_fg.dll 和 libxell.dll 运行完整生产 Generate 路径：1080p，2x/6x，各含完整输入和 atlas 输入。对照保留的升级前 EXE；每次 128 对帧，64 对预热，末对读回不计时。
- 2x 的计数均为 generated=64、repeated=0、CUDA launches=2667、fallbacks=0；6x 均为 generated=320、repeated=0、CUDA launches=9652、fallbacks=0。最后一对的全部生成图与升级前逐字节一致。

单次进程 GPU pair 均值（毫秒），只作此次兼容验证记录：

| 场景 | 升级前 | v1.7.3 资源 |
| --- | ---: | ---: |
| 完整输入 2x | 0.995 | 0.856 |
| atlas 输入 2x | 0.731 | 0.980 |
| 完整输入 6x | 2.488 | 2.689 |
| atlas 输入 6x | 2.668 | 2.688 |

未锁 GPU 频率，单次测量存在调度/负载波动，不能据此认定性能提升或资源升级导致回退。内核、输入和输出工作量相同；本次没有证明游戏帧数、GPU 耗时或输入到显示延迟改善。离线生成图一致也不等同于所有游戏画质均已验证。原始日志、指标及全部图像在 build/mfgu-upgrade/validation/，summary.json 包含每张生成图摘要。

来源：[v1.7.3 发布说明](https://github.com/dashdogy/MFG-Unlocker/releases/tag/v1.7.3)、[对应 CUDA 生成脚本](https://github.com/dashdogy/MFG-Unlocker/blob/753953773d4925bece82f92f191d0747b9973105/source/native/xess/cuda/generate_cuda_layers.py)、[延迟控制器](https://github.com/dashdogy/MFG-Unlocker/blob/753953773d4925bece82f92f191d0747b9973105/source/native/xess/latency_pacing.h)。
