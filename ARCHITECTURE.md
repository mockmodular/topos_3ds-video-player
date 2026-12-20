# Topos 播放器架构

播放器在一个进程里运行。界面负责表达用户操作，播放控制线程决定当前文件和播放阶段。读包、视频解码、转换和音频线程通过队列协作。界面主线程先处理输入，再按时钟绘制画面。

## 改功能时从哪里开始

| 需求 | 入口 | 谁持有状态 |
| --- | --- | --- |
| 添加皮肤、按钮、进度条 | `source/ui`，`vid_player.h` 和 `vid_seek_engine.h` | 界面线程轮询输入并绘制，按轮读取 `PlayerView`。触摸坐标在界面换算成毫秒 |
| 切片、暂停、跳转、播完 | `source/player/vid_decode.c` | 控制线程持有 `PlaybackSession`，`vid_playback.c` 发布播放阶段、手动暂停和 HOME 暂停 |
| 取包、缓存、片尾和音频重试 | `source/player/vid_pump.c` | 控制线程借用当前会话执行一次调度，随后回到控制循环 |
| 线程通信、队列、唤醒与清理确认 | `source/media/vid_conveyor.c` | `vid_pipeline.c` 管理线程和队列寿命，`vid_conveyor.c` 管理消息和交接规则 |
| 视频解码和转换调度 | `source/media/vid_video_decode.c`、`vid_convert.c` | 解码线程接收压缩包，转换线程判断跳转目标、取得画面并提交纹理 |
| 硬解、软解和转色路径 | `source/media/vid_backend_config.c`、`vid_frame_backend.c`、`vid_frame_upload.c` | 初始化和回退、逐轨选择与帧数据处理、纹理上传分别维护 |
| 文件打开和音轨 | `source/media/vid_media.c` | 初次打开选择音轨，跳转重开沿用已选音轨。音频处理、读包和线程生命周期分别在同目录的独立文件 |
| 画面同步、时间轴 | `source/timing` | 时钟持有音频格式，界面通过快照读取时间 |
| 双眼、景深、画面尺寸、滤镜 | `source/renderer/vid_display.c` | 显示策略只用参数计算。布局与纹理由 `vid_layout.c` 和 `vid_texture.c` 保存，帧队列的索引由 `media/vid_frames.c` 维护 |
| 字幕解析、设置、启动 | `source/subtitles`、`source/storage`、`source/app` | 平台相关实现放在 `source/system` |

## 一次操作如何穿过模块

1. 界面轮询开始时调用 `Player_capture()`，本轮从 `Player_view()` 读取。不要把返回的指针交给另一线程或留到下次轮询。
2. 打开文件时，`Player_open()` 保存请求。控制线程取走最新请求并更新会话编号。换片先停旧任务，再释放相关资源。打开失败也走关闭流程。
3. 拖动进度条先预览，松手后提交。控制线程取目标并发起跳转。会话编号防止上一部影片的控制操作影响新片，读包、音频和视频线程按跳转编号丢弃过期工作。视频解码清理后再通知转换线程，控制线程收到当前编号的全部清理确认后才重新打开文件。停机和资源清理消息始终需要处理。
4. 手动暂停、HOME 暂停分别记录。缓冲或跳转完成后按两者决定是否播放。自然播完保留最后一帧、已打开的文件和正在进行的跳转预览。松手按目标定位，按播放键从头重播。文件提前结束时，只有最后位置在标称片尾的 1.5 秒容差内才对齐片尾。
5. 界面按会话编号切换观看记录，即使两次轮询间已完成换片也能区分。界面消费打开结果和场景变化，按需唤醒底屏、清除按键。界面只依赖公开的播放、设置和跳转接口。底屏控件绘制在 `vid_panel_widgets.c`，上屏时间与空闲画面在 `vid_panel_top.c`。

## 数据归属和线程边界

| 数据 | 谁修改 | 其他模块怎样读取 |
| --- | --- | --- |
| 文件、播放意图、跳转目标和待发音频 | `vid_decode.c` 持有控制线程私有会话，`vid_pump.c` 只在一次调度期间借用 | 对外使用 `Player_view()` 和 `Playback_read()`，工作线程通过 `Vid_seek_plan()` 取同一次发布的目标、预读起点和重试次数 |
| 音视频参数、已选音轨、每轨后端 | `vid_media.c` 在打开、重开或关闭时更新，重开前先等工作线程清理完毕 | 控制线程和工作线程通过 `Vid_media_info()` 短期只读访问，不能跨关闭或重开保存内部指针 |
| 帧时间、宽高、像素比例、立体模式 | 媒体模块发布后由 `vid_layout.c` 保存显示快照 | 绘制时读取 `Vid_presentation()`，由渲染线程维护翻帧时间。控制线程根据缓冲数量更新时间轴，绘制无需读取解码器 |
| 片尾、解码排空、转换中和待播音频计数 | `vid_progress.c` 封装原子读写和排空状态转换 | 按用途调用进度接口，跳转或关闭后到达的旧排空确认不能覆盖重置 |
| 像素和纹理 | 转换线程持有单帧任务，纹理槽由帧队列和渲染模块管理 | 后端处理像素，转换线程在上传和发布前检查跳转编号，每次取得帧后统一释放资源 |

`vid_state.h` 保留公共类型和常量。修改模块边界后运行 `scripts/check_module_boundaries.py`，检查直接队列访问、解码器访问、内部头文件依赖和状态归属。

## 后端的选择和回退

初次打开或跳转重开时，`Vid_backend_configure()` 根据设备、编码和尺寸尝试 MVD 或 Y2R，按实际初始化结果为每条视频轨道绑定后端。失败时选择可用的处理路径。每帧仍检查直接写入纹理的实际尺寸和可用性，在不满足条件时使用缓冲路径。直接转换持有的 FFmpeg 帧引用在 DMA 结束或停止确认后才能释放。

## 队列与数据交接

- 音频队列满时，控制线程只保留一段已解码的音频。入队每次最多等待 5 毫秒，失败后先检查控制命令，再重试同一段。送达前不取下一包，也不判定片尾。跳转、换片和退出会释放尚未送达的音频。
- `VidConveyor_send_audio_chunk` 成功后清空调用方的指针，音频线程接管内存。队列满返回 `DEF_ERR_TRY_AGAIN`，其他错误走关闭流程。音频跳转请求插到队首，清队列时只接受当前跳转编号，并保留停止请求。
- 视频队列传递轨道索引，实际压缩包放在解码器每轨一个的暂存位置。`FINISHED_COPYING_PACKET` 表示可以复用该位置。若要允许多个视频包同时排队，需要让每个队列元素独立持有包引用，并在取消时释放。
- `VID_PIPELINE_DIAG=1` 开启统计。队列操作持锁时记下峰值，其他计数按字段原子读取。更换开关时要换构建目录。

## 快速验证

在项目根目录的开发环境中执行。模块边界检查只需要 Python，其余检查还需要主机 GCC，流水线测试用到 pthread。

```sh
python -B scripts/check_session_switch.py
python -B scripts/check_player_controls.py
python -B scripts/check_display_policy.py
python -B scripts/check_subtitle_depth.py
python -B scripts/check_module_boundaries.py
python -B scripts/check_conveyor_seek.py
python -B scripts/check_packet_refill.py
python -B scripts/check_playback_flow.py
python -B scripts/check_safety_fixes.py
python -B scripts/check_timeline.py
```

使用已配置 devkitARM 的 MSYS 环境构建。迁移目录或切换日志选项后使用新的构建目录，避免旧依赖路径和编译参数残留。Makefile 按文件名生成对象，不同目录也要避免同名源文件。

```sh
make BUILD=build-release TARGET=topos-latest all check_cia_banner
make BUILD=build-log TARGET=topos-log DEF_NO_LOG=0 3dsx
```

真机回归重点检查硬解和 Y2R、3D 滑杆与单眼切换、HOME 返回、底屏唤醒和 CIA 安装后的横幅声音。

## 可复现的模拟器诊断

诊断代码在 `scripts/runtime_probe.h`。只有 `scripts/runtime_probe.py prepare` 创建的**独立副本**会接入它。常规构建无需改开关，也不会生成诊断文件。保留副本可重复运行，删除副本即可移除测试入口。

环境需要 Python 3、支持 libx264 的 FFmpeg、devkitARM 和已配置音频的模拟器。请使用独立的测试 SD 卡目录。测试会自动打开样片、修改临时设置并退出，覆盖该卡根目录的 `probe.tsv`。不要在日常使用的存档里运行。

1. 在项目根目录执行 `python -B scripts/runtime_probe.py prepare ../topos-probe`。输出路径必须尚不存在，且在项目目录外。
2. 进入生成的目录执行 `make TARGET=probe 3dsx`。将 `samples` 内的 9 个文件放入测试 SD 卡根目录。
3. 用模拟器启动 `probe.3dsx`，运行期间无需操作。脚本会在约 85 秒的模拟时间内完成 55 步操作。
4. 在项目根目录执行 `python -B scripts/runtime_probe.py verify /path/to/probe.tsv`。检查器核对 43 个检查点及退出标记。按固定时间采样，慢设备若超时，先查看对应步骤的轨迹。

音频压力测试在 `prepare` 和 `verify` 两条命令末尾都加 `--audio-stress`，使用新的独立副本。该副本将音频队列缩到 4 项，每 12 段音频让消费线程停 16 毫秒。退出时在同一张测试卡写入 `probe-diag.tsv`，记录音频队列峰值、入队重试数、成功发送数、发起和完成的跳转数。验证器会检查队列确实填满且触发过重试。正式构建不接入这些模拟操作。

`probe.tsv` 每行以制表符分隔，依次为运行毫秒、已发操作数、会话编号、跳转编号、播放阶段、手动暂停、HOME 暂停、位置毫秒、时长毫秒、拖动、SBS、面板、等待首帧、可用线性内存字节、文件名、视频编码、音频编码。播放阶段依次为 0 空闲、1 打开中、2 播放、3 暂停、4 缓冲、5 准备跳转、6 定位中。退出清理完成时追加 `SHUTDOWN OK`。

触摸从 HID 回调注入按下、移动与松开。HOME 通过应用内暂停与恢复接口模拟。其余动作主要调用播放器命令。日志适合定位状态和资源异常，画面、声音和系统级挂起仍需在设备上观察。
