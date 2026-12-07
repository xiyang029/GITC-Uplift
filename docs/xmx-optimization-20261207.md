# XeFG 流程优化，2026-12-07

## fatbin 与调用约定

本项目的 fatbin 是打包的 CUDA GPU 内核二进制，不是普通 Windows DLL。cuda_route.cpp 用 NVAPI 创建内核并在原来的 D3D12 命令列表上启动它们。所谓“接口”包括 cuda_layers.h 列出的 16 个内核符号、128 线程的启动约定、xefg_cuda_params.h 的 104 字节 XefgCudaParams、描述符对象类型、张量/权重布局和每层网格。换包时必须同时兼容这些约定，文件扩展名相同并不足够。

## 最终保留的实现

- 内部 GPU 诊断每 16 对真实帧采样一次，减少时间戳命令、ResolveQueryData 和读回 Map 的频率，保留非阻塞诊断。
- 多帧计时到最后一次请求输出复制后才结束，覆盖所有批量生成输出及超模型容量的重复输出。此数值是命令队列上的区间，不是输入到显示延迟；游戏内读回仍采用帧龄估计，离线基准使用 fence 确认完成。
- 超过模型容量时，OutputReal 只在 requestedIndex=1 复制一次，避免索引被限制到 1 后重复复制真实帧。
- 保留上一轮正确的有效区域读取、CUDA Tensor Core 和 DP4A 回退，没有修改历史纹理布局、模型权重或卷积 fatbin。

## 已撤回的试验

曾尝试把深度/运动矢量有效区域保存到紧凑历史纹理，以区域原点 (0,0) 交给 XeFG。该方案在 1080p 有效区域位于 2048×1152 atlas 时，把两帧历史输入的分配从 70 MiB 降到 63.875 MiB，图像逐字节一致；但多轮 GPU 耗时不稳定，出现明显回退。

全模型紧凑捕获的 6x atlas 五轮中位数慢约 6.3%；改为只在单张模型采用后，最终 2x atlas 三轮从 0.698 ms 升到 0.974 ms。因此最终撤回了整个紧凑捕获方案，显存节省不属于最终插件的收益。实验数据分别在 build/xmx-opt-final/all-models-compact-summary.json 与 single-model-compact-summary.json，实验头保存在 build/xmx-compact-experiment.hpp。前一轮 2x 约 26% 的结果未稳定复现，不能作性能承诺。

## 对照方法

对照是本轮开始时的生成器快照 build/xmx-opt-baseline.hpp，已经包含上一轮有效区域读取修复；两版使用同一 host、CUDA 路由、fatbin、Intel DLL。只比较本轮生成器改动，不是两套完整游戏插件的黑盒对照。

基准现在复用输入纹理，在计时区间外上传每对真实帧。128 对帧在同一命令列表连续执行，前 64 对预热，最后一对保存每张生成图而排除计时，剩余 63 对用于计时；所有读回先等待 fence。最终每个场景每版执行 3 次独立进程，交替顺序。分辨率 1920×1080、RGBA8，移动棋盘与静态背景。统计各轮进程均值的中位数并保留其范围。

GPU 时钟未锁定，Windows 队列调度和其他负载仍会影响数值。上一轮逐帧创建资源与等待的结果不能与本轮连续工作负载直接计算优化比例。此前“新版更慢”是那组观测，并未证明生成算法本身变慢；普通输入没有更换网络或卷积内核。更低频的诊断命令是确定的工作量减少，不等于已经证明所有场景 GPU 时间下降。

原始最终数据在 build/xmx-opt-final，包含各轮 metrics.json、日志、最后一对的所有 generated-N.ppm 及解析参考图。连续 GPU 工作负载仍不等同于游戏呈现，未测游戏 FPS 或端到端延迟。

复现（在已配置的 VS 编译环境中构建 uplift_xmx_pipeline_benchmark）：

    & C:/GITC-Uplift/build/release/uplift_xmx_pipeline_benchmark.exe C:/Optiscaler C:/GITC-Uplift/build/xmx-opt-final/recheck 1920 1080 5 1 128 64 128

最后三个可选参数依次为总帧对、预热帧对、每次提交的帧对；未指定时为 40、8、1。最后一对在两种模式下都不计入时间，以便保存每张生成图。

## 构建复核

本机 Ninja 对本地化 MSVC 的头文件依赖跟踪不完整。一次撤回试验后，测试程序未重新编译，实际分配大小揭示它仍在执行旧捕获布局；该轮数据标为 stale-header-summary.json，不作为最终结果。最终强制触碰并重编译 hook.cpp、native_nr_regression.cpp、xmx_pipeline_benchmark.cpp，构建日志为 build/xmx-opt-diag-build.log。最终脚本逐轮断言整图捕获分配为 66977792 字节、atlas 为 73400320 字节，确保紧凑捕获已撤回。

## 最终版本实测

单位 ms/真实帧对，包含全部生成帧；括号为三轮进程均值范围。越低越好。

| 场景 | 修改前 | 修改后 | 中位数变化 |
| --- | --- | --- | --- |
| full-2x | 1.003（0.771–1.049） | 0.730（0.684–1.068） | -27.3% |
| atlas-2x | 0.717（0.700–0.961） | 0.834（0.779–1.009） | 16.3% |
| full-6x | 2.665（2.485–2.712） | 2.702（2.485–2.714） | 1.4% |
| atlas-6x | 2.713（2.705–2.724） | 2.620（2.483–2.760） | -3.4% |

最终四个场景最后一对的所有生成图逐字节一致（6x 全部五张）。2x 每轮完成 64/64 请求，6x 为 320/320；重复帧和 CUDA 回退均为零。没有证实新的画质提升，但保留此前有效区域修复，没有用少生成帧换耗时。

耗时依然有升有降，范围明显重叠，atlas 2x 本轮中位数更慢。因此不宣称最终版本在全部场景提速或 FPS 增加。已确认的是诊断采样命令减少 93.75%、容量回退时避免重复复制真实输出，以及多帧计时范围修正。游戏实际 FPS 与操作延迟尚未测量。

## 验证与部署

Release 构建、native NR GPU/像素回归、CUDA 包装层/DP4A 回退回归均通过。新增检查实际调用 Generate，验证时间戳直到第 5 次输出才闭合，容量回退时不再次复制 OutputReal。真实 NVAPI 的 INT8 Tensor Core 卷积与 1024 字节输出 oracle 通过。git diff --check 通过。

已部署到 C:/Optiscaler/gitc-uplift.addon64，SHA-256 为 1AD70A3C60DF05FD20F2B087F184F3889433162D4B99DE70D43718D78BC40FE6；旧插件备份目录为 C:/Optiscaler/Uplift-backups/xmx-diagnostic-opt-20261207-113054。未替换 Intel/NVIDIA DLL。已运行游戏中的实例需要重新启动才能加载新插件。
