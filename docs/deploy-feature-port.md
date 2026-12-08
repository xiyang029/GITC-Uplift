# deploy 功能挑拣记录

本次从 `upstream/main` 创建本地 `deploy`，以文件和代码块挑拣当前 `dev` 的功能及必要依赖。
没有执行分支合并，没有重放整段开发历史，没有创建提交。

- 上游基线：`82db9512097c50057676f134e1bbc45a002764ca`（GITC Uplift 2.1.0）。
- 功能来源：`5a3117ac04c4a8d0d737f16410b28b9e2d7f0f02`（当前 dev）。
- 基线通过 `git fetch upstream main` 更新后确定。

## 挑入的功能

| 功能 | 主要实现和连接点 |
| --- | --- |
| FOV 边缘缩放、独立横纵边缘密度 | `src/nr/foveation.hpp`、`shaders/foveation.hlsli`、颜色/运动矢量处理、`sources/work_size` |
| 自定义分辨率高度 | `ui/settings_schema` → `addon/frame_config` → `addon/stage_math`；包含释放滑块时应用和设置持久化 |
| DLSS SR / RR 预设和渲染比例 | `addon/dlss_swap`、`addon/dlss_ratio`、`addon/dlss_settings`、NGX 创建/求值钩子 |
| DLSS FG / Dynamic MFG | `addon/fg_preset`、`addon/sl_fg_hooks`、运行时能力读取和原始设置恢复 |
| Reflex / 帧率限制 | `addon/reflex_override`、`addon/reflex_limiter`、NVAPI 连接、设置和热键；仅使用原生 Reflex，没有原生设置或请求被拒绝时不回退软件锁帧 |
| FG multiplier Off UI correction | `addon/sl_fg_hooks`、HUD 标签/合成和 Before FG 路由 |
| XMX | `src/xmx/`、运行时选择、崩溃保护、XeSS 资源生成和依赖获取 |
| 外部 NVFP4 / FP8 模型 | `src/nvfp4/`、`addon/nvfp4_hook`、NR 会话/特征初始化、模型选择与失败恢复 |
| native NR 三种模式 | 六参数/模型覆盖；After / Replace 仅读取 Color、Depth、Motion，其余处理参数使用 Uplift；输出区域与帧归属保护 |
| 完整 UI 面板 | `src/ui/`、私有 ImGui 上下文、面板渲染、字体、双语、快捷键和预览工具 |

面板对应的 NR 图像处理也在本次范围内：保留原有稳定、稳定时长、细节稳定，以及曝光适应和重建接入。稳定切场恢复为上游平均亮度变化超过 1.5 档的判定，不再使用新增的色调分布跨度判定。
恢复 dev 的独立“NR 变化稳定”、专用历史缓冲、着色器和 D3D12 / Vulkan 接入；其时间常数固定为 60 ms，仅保留开关，旧配置键 `StabilizeChangeMs` 忽略且不再写入。高级页恢复 2.1 的 FG 活动统计。
上游已有稳定、曝光和重建功能；`ChangeField`、`Rebuild` 和 `StabilizeRate` 的函数体仍与上游一致，不能将这些功能全部视为新增。
未使用的上游源文件仍保留在仓库，构建目标按实际接口选择编译文件。

## 与直接合并 dev 的区别

- Edge-aware 上采样恢复为 `82db9512097c50057676f134e1bbc45a002764ca` 的 4×4 联合双边算法、固定核参数和原图引导；移除基频增益、暗部衰减、密度渐变及相关设置，仅保留 FOV 所需的坐标映射。
- 外部模型保留 NVFP4 Original、NVFP4 2x 和 NVFP4 3x；2026-12-08 起重新带入自定义 FP8 2x/3x（预设 17–20、23–24，见 `nvfp4-upstream-port.md`），内置 `B: Small FP8` 和共用前馈内核保持不变。
- 保留上游的客户端、辅助进程通信协议和请求流程，没有带入 `FRAME_RUN` 批处理和独立超时重构。
- 辅助进程只适配新面板提交后的设置及工作尺寸，不改写其传输流程。
- D3D11 桥只补入 FOV 使用的运动输入年龄、计时样本寿命和录制释放。
- 带入设备移除后拒绝复用分配器的修复；模型失败回归在缺少此修复时确认失败。
- 保留上游的通用桥接清理、状态追踪兼容分支和其他与所选功能无关的变更。
- 主 `LICENSE` 和 README 的许可链接恢复上游 MIT；NVFP4 的第三方 GPL-3.0 文本单独保存在 `LICENSES/NVFP4-GPL-3.0.txt`。
- 未选入通用清理回归、辅助进程协议回归、项目总结和独立优化文档。
- 功能挑入阶段保留上游文件；后续工作区清理只删除已被替代或无引用的实现，XMX vendor 仅重命名两处遮蔽的局部变量，受保护 ABI 内容保持不变。

## 暂存审查后的修复

- `UICorrection` 按面板选项统一保存为 Off=0、On=1，默认 Off；不再兼容旧 Auto/Off/On 数值。
- 删除 `ConfigVersion` 字段、配置项和曝光迁移，以及旧 `AutoExposureMode` 的读取和回写。曝光和混合值直接按当前配置读取；旧键忽略，不迁移。
- 原生 NR 模式复用左右切换和右侧 radio，移入“高级 → 路由”；右侧说明只展示当前模式的参数范围、输入输出和失败回退，中英文同步。
- 恢复 `Mask` Auto/Off，并将开关接回面板和帧配置。
- 恢复第 2–10 层独立亮度／颜色强度的设置、保存、面板及 D3D12 / Vulkan resolve 着色器，在人脸保护之前执行；跟随第 1 层时不应用该层独立强度。
- 取消 HELD 自动锁定测光；固定曝光仅用于诊断。超过有效范围仍须至少 8 个样本并持续 1 秒才锁定，录制中断清除未完成判定而保留已有锁定。
- 曝光遇到平均测光锚点变化超过 1.5 档时恢复立即跳转目标；普通变化保留最终混合目标的速率限制、独立测光状态、录制时读回和实际应用曝光诊断。
- 恢复上游 CPU 参考图像数学函数，保留紧凑低频历史、融合变化提取／合成、减少复制、命令录制生命周期及队列同步优化。
- 不恢复无效的隐藏 DLSSQualityMode / DLSSAutoExposure 覆盖，不重新引入 ID 22 模型。

## 暂存精简

- 删除独立 native NR 句柄探测工具及构建、文档入口；保留 native NR 回归及共用测试资源。
- 恢复历史相关滑块的 100ms 合并提交：第 1–10 层的结构、局部色调、皮肤结构及人脸保护；释放或离开控件时立即提交最终值。节流在共用面板编辑入口完成，各渲染路径和辅助进程收到已提交的值。分辨率和 FOV 保持释放后应用。
- 恢复无关注释、格式和公共访问接口；撤销 NR 诊断／释放方法、D3D12 屏障的独立头文件抽取，删除未引用的 D3D11 纹理头；保留功能和资源生命周期修复。

后续清理保留 2.1.0 的 `FrameTrigger` 效果前延后调度；独立 HUD inputs only 设置由 FG multiplier Off 替代，不迁移旧键，常规状态卡的重复 NR 开关保持删除。Streamline 的控制 API 和状态字段统一使用 panel FG Off 命名，实际 HUD 合成的 `inputs_only` 标志与有效回归保留。Off 路径文档改为 [fg-off-ui-correction.md](fg-off-ui-correction.md)。XMX 生成命令补齐生成头等副产物及 pinned ASI 依赖，缺失生成头可自动重建。

## 验证入口

Mask Auto/Off 决定是否使用 UpliftMask.fx。实验性 MaskBlendMode 0–3（默认 1）用于 Uplift 自己的 D3D12/Vulkan NR 层，独立设置的后续层也使用同一值。隐藏的 Performance 1–6（默认 3）继续传入 NR 特征创建。原生 NR 仅覆盖 Style、Intensity、Local Tone、Local Structure、Skin Structure、Auto Mask 六个参数，保留游戏自己的 MaskBlendMode。旧 INI 中的 DLSSQualityMode 和 DLSSAutoExposure 会被忽略。

对 Naraka 的上述 DLL 静态反汇编确认：Performance 对应的 NGX 键为 PerfQualityValue，Uplift 创建特征时传入 Performance - 1。sl.dlss_nr.dll 的 setDLSSNRScalingRatio（RVA 0x3A230）只接受模式 3/6（MaxQuality/DLAA），写入该键后调用 DLSSNRComputeScalingRatioCallback；nvngx_dlssnr.dll 的 ComputeScalingRatioCommon（RVA 0x12740）读取该键，值 2/5 对应比例 1.0，值 4 对应 0.85，其他值返回不支持。这只证明缩放比例查询路径使用了该字段，未证明特征创建或推理用它切换质量/速度。Uplift 的自建 NR 路径直接指定 ScalingRatio = 1，未调用上述比例查询回调。

构建：`build.cmd release`、`build.cmd debug`、`build.cmd release-x86`。

回归目标：

- `uplift_deploy_features_regression`：配置、三个阶段的自定义高度、独立 FOV 轴、释放时应用、五个外部模型和内置小模型的会话映射、已移除选项的拒绝，以及旧配置迁移、Mask Auto/Off、原生蒙版模式、隐藏 Performance、逐层强度和曝光有效性判定。
- `uplift_panel_smoke`：中英文六个面板页、字体纹理生命周期和绘制数据。
- `uplift_dlss_ratio_regression`、`uplift_dlss_swap_regression`：SR/RR 比例、预设切换、冷却和恢复。
- `uplift_fg_hud_inputs_regression`、`uplift_hud_present_regression`：FG/HUD 生命周期、路由和像素合成。
- `uplift_reflex_limiter_regression`：Reflex 模式、帧率限制和恢复。
- `uplift_native_nr_regression`：三种模式互斥、严格三输入读取、六参数恢复、替换回退、像素/区域、FOV 深度与运动映射和普通 Source 回退。
- `uplift_nvfp4_scratch_regression`、`uplift_nvfp4_failure_regression`：模型隔离、临时资源、内核失败和设备移除。
- `uplift_nr_regression`、`uplift_vk_nr_regression`：NR/面板依赖的 D3D12 与 Vulkan 图像处理；包含逐层强度的 CPU/GPU 对比、切场曝光跳转及普通变化限速。

每项构建和回归的本地输出保存在 `.git/deploy-port/`，该目录不进入提交。
回归使用受控测试资源和测试宿主；不等同于游戏内对实际 DLSS/XeFG 运行时和外部权重的兼容性实测。
