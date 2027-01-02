<!-- ~/workspace/code/snes-mini/README-lyrical-draft.md -->
# CHRONO CORE

### SNES on a 2026 CPU

> 老灵魂，新肌肉。Old soul, new muscle.

![shot](chrono3d-300.png)

## Why

1990年的冬天，一个孩子趴在电视机前，看Mode 7的地平线向自己扑来。他不知道那是仿射变换，只知道世界在动。

三十多年后，API还在，机器换了。SNES的形状、SNES的语言，跑在2026年的CPU上——水晶塔升起来，能量环转起来，立方体从耳边飞过去。老灵魂，新肌肉。

这不是怀旧。这是把当年的梦，用今天的算力再做一遍。

从棺材里跳出来的SNES玩家，手里还攥着手柄。

## 第一章：水晶塔

`chrono3d.c` 是起点：一座刻面水晶塔，三道能量环逆着转，霓虹楼群从棋盘格地面两边退过去，星空和月亮在远处看着。没有贴图文件，没有模型文件——每一帧的几何都在CPU上现算、现拼、现交出去。600帧，软件Vulkan真渲染，一帧都不许假装。

先说实话：真SNES跑不了这个。3.58MHz的CPU、128KB内存、没有多边形管线的PPU，扛不住每秒五十万次顶点更新。这不是给老机器的情书复刻，这是老机器的语言，借2026年的肌肉重新开口说话。

**SNES on a 2026 CPU.** 就这一句，不吹第二句。

## 第二章：没人投币的时候

街机厅里最孤独的画面，是没人玩的时候机器自己演的那一轮。

标题亮起来。选飞行员。任务简报。战机冲进城市峡谷，僚机在两边，敌机迎面扑来，能量门一道接一道；冲出大气层，陨石带里翻滚；母舰压满整个屏幕，炮塔先碎，核心最后炸成一团火；结算，分数定格——然后画面暗下去，标题重新亮起来。

75秒，4500帧，一轮完整演示，自己演给自己看，演完回到片头，再演一遍。像当年机厅角落里那台没人投币的机器，屏幕亮着，声音开着，等下一个放学的人推门进来。

这就是 `attract.c` 和 [attract-demo.mp4](attract-demo.mp4)。画面、模型、音乐、音效全部原创、全部程序生成。没有借来的素材，只有借来的梦。

![title](attract-title.png)
![level](attract-level.png)
![space](attract-space.png)
![boss](attract-boss.png)

## 第三章：把梦拆成引擎

演一轮不难，难的是演一百轮，每一轮都一模一样。

所以演示底下长出了一台引擎：`chrono_engine`，14个模块。时钟只许有一个，时间一格一格往前走，谁也不许偷偷加速；事件排队，关卡按表推进，实体生老病死都有账本，分数一分一分记，粒子有种子，声音按帧对齐。还有三双眼睛盯着它：逐帧日志、烧录的帧号时码、自动关键帧截图——跑偏一帧，当场抓现行。

拆完之后拿拆之前的画面逐帧对：30个关键帧，逐比特相同。100轮循环，哈希全同。梦可以浪漫，工程不许含糊。

模块表、接口、依赖规矩、验收标准——那些是技术reference，不住在README里，住在 [ENGINE-DESIGN.md](ENGINE-DESIGN.md)。游戏设计在 [GAME-DESIGN.md](GAME-DESIGN.md)，吸引模式规格在 [ATTRACT-DEMO.md](ATTRACT-DEMO.md)，那次后半段减速的教训在 [QA-attract-speed.md](QA-attract-speed.md)，整机冻结验收在 [P3-FREEZE-REPORT.md](P3-FREEZE-REPORT.md)。

## 怎么跑

需要 [nativeshvc](https://github.com/jeff-strutb/nativeshvc) 的Vulkan后端。构建、渲染、出片、跑测试的命令都在 [ENGINE-DESIGN.md](ENGINE-DESIGN.md) 和 `tests/` 里——`sh tests/run.sh` 一条命令，单元测试、4500帧真渲染、关键帧oracle、日志回归，全跑给你看。

## Credits

C, [nativeshvc](https://github.com/jeff-strutb/nativeshvc), Vulkan, Mesa lavapipe, FFmpeg.

---

三十多年了。地平线还在向我们扑来。

这次，我们自己写引擎，自己演给自己看——等下一个推门进来的人。
