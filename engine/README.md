# nshvc_engine — 可复用 3D demo helper（单头文件）

给 nativeshvc demo 复用的最小 helper 层，attract 吸引模式在用。
14 模块通用引擎见 `chrono_engine.h/.c` 与 `../ENGINE-DESIGN.md`。

## 文件
- `nshvc_engine.h` — 动态 mesh 构建器、爆炸粒子（static inline，零链接）
- `chrono_engine.h/.c` — 14 模块引擎（core/event/timeline/log/audio/input/
  particle/overlay/keyframe/render_adapter/state/entity/score/level）
- `synth_attract.py` — attract 75 秒 BGM + 音效程序合成（numpy，无采样素材）

## 复用方法
```c
#include "nshvc/nshvc.h"
#include "engine/nshvc_engine.h"   // 编译加 -I<demo根目录>

static nshvc_mesh_vertex dyn_v[90000];
eng_dyn d = {dyn_v, 0, 90000};
eng_dbox(&d, cx, cy, cz, hw, hh, hd, 0xFF2450C8);   // 每帧重建（instance 无旋转）
eng_explosion(&d, ex, ey, ez, age_frames, seed);    // 火球+闪光+碎片+烟，age 0..50
nshvc_mesh_write(dyn_mesh, dyn_v, d.n);
```
画面骨架（attract.c 实证）：天空图与 3D 分两个 draw list
（`nshvc_picture_lists(lists,2,0)`），地面静态 mesh + 动态 mesh，
HUD/粒子走屏幕空间 `nshvc_draw_tris`，view 旋转矩阵手写 roll/pitch。

## 声音
`synth_attract.py` 按帧时间轴（60fps）合成 BGM 与激光/爆炸/过门等
事件音效，输出 `attract.wav`，与 4500 帧画面对齐。
