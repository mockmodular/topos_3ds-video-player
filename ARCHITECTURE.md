# Topos 播放器架构

播放器在一个进程里运行。界面负责表达用户操作，播放控制线程决定当前文件和播放阶段。读包、视频解码和转换线程通过队列协作，绘制线程按时钟消费画面。

## 改功能时从哪里开始

| 需求 | 入口 | 谁持有状态 |
| --- | --- | --- |
| 添加皮肤、按钮、进度条 | `source/ui`，`vid_player.h` 和 `vid_seek_engine.h` | 输入和绘制线程分别读自己的 `PlayerView`。触摸坐标在界面换算成毫秒 |
| 切片、暂停、跳转、播完 | `source/player/vid_decode.c` | 控制线程持有 `PlaybackSession`，`vid_playback.c` 发布播放阶段、手动暂停和 HOME 暂停 |
| 文件打开、音轨、硬解回退 | `source/media/vid_media.c` | 初次打开选择音轨，跳转重开沿用已选音轨。音频处理、读包和线程生命周期分别在同目录的独立文件 |
| 画面同步、时间轴 | `source/timing` | 时钟持有音频格式，界面通过快照读取时间 |
| 双眼、景深、画面尺寸、滤镜 | `source/renderer/vid_display.c` | 显示策略只用参数计算。布局与纹理由 `vid_layout.c` 和 `vid_texture.c` 保存，帧队列的索引由 `media/vid_frames.c` 维护 |
| 字幕解析、设置、启动 | `source/subtitles`、`source/storage`、`source/app` | 平台相关实现放在 `source/system` |

## 一次操作如何穿过模块

1. 界面轮询开始时调用 `Player_capture()`，本轮从 `Player_view()` 读取。不要把返回的指针交给另一线程或留到下次轮询。
2. 打开文件时，`Player_open()` 保存请求。控制线程取走最新请求并更新会话编号。换片先停旧任务，再释放相关资源。打开失败也走关闭流程。
3. 拖动进度条先预览，松手后提交。控制线程取目标并发起跳转。会话编号防止上一部影片的控制操作影响新片，跳转编号用于过滤过期的转换线程确认。停机和资源清理消息始终需要处理。
4. 手动暂停、HOME 暂停分别记录。缓冲或跳转完成后按两者决定是否播放。自然播完保留最后一帧、已打开的文件和正在进行的跳转预览。松手按目标定位，按播放键从头重播。文件提前结束时，只有最后位置在标称片尾的 1.5 秒容差内才对齐片尾。
5. 界面按会话编号切换观看记录，即使两次轮询间已完成换片也能区分。界面消费打开结果和场景变化，按需唤醒底屏、清除按键。播放器内部仍有通过 `vid_state.h` 共享的音视频参数和工作线程标志，新增界面代码不要依赖它们。

## 快速验证

在项目根目录的开发环境中执行。前四项需要 Python 和主机 GCC，模块边界检查只需要 Python。

```sh
python -B scripts/check_session_switch.py
python -B scripts/check_player_controls.py
python -B scripts/check_display_policy.py
python -B scripts/check_subtitle_depth.py
python -B scripts/check_module_boundaries.py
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

每行以制表符分隔，依次为运行毫秒、已发操作数、会话编号、跳转编号、播放阶段、手动暂停、HOME 暂停、位置毫秒、时长毫秒、拖动、SBS、面板、等待首帧、可用线性内存字节、文件名、视频编码、音频编码。播放阶段依次为 0 空闲、1 打开中、2 播放、3 暂停、4 缓冲、5 准备跳转、6 定位中。退出清理完成时追加 `SHUTDOWN OK`。

触摸从 HID 回调注入按下、移动与松开。HOME 通过应用内暂停与恢复接口模拟。其余动作主要调用播放器命令。日志适合定位状态和资源异常，画面、声音和系统级挂起仍需在设备上观察。
