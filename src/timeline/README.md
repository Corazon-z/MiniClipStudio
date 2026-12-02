# 时间轴语义

路径：`src/timeline/`。整个仓库是产品，本目录是一个职责模块。

## 职责

裁剪/分割/速度/时间映射与轨道规则。

## 状态与实施规则

`SingleTrack.h/.cpp` 已实现固定 30 fps 的单轨时间映射、区间校验和分割。上层窗口负责选择和刷新，导出模块按同一组片段区间处理 FFmpeg 数据。 [S10 验收与流程](../../docs/EDITOR_TIMELINE.md)

`ClipHistory.h/.cpp` 为片段清单保存有界撤销记录、重做记录和保存点。 [S11 验收](../../docs/EDITOR_REVIEW.md)

`TimelineGeometry.h/.cpp` 负责整数格与像素的双向换算、切点吸附、调序和裁剪边界校验。图形控件在 `apps/desktop/TimelineStrip.cpp`，通过窗口消息向编辑器提交片段修改。 [图形时间轴](../../docs/EDITOR_TIMELINE_STRIP.md)

先完成正确、可验证功能，再根据测量优化；每个新函数解释输入/输出、错误、所有权和线程。不得把占位类当成实现；不为每个目录机械增加DLL或线程。
