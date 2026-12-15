# RISC_V_fpga

Tang Primer 25K (Gowin GW5A-LV25MG121) 上で動作する RISC-V 互換 32ビット CPU を
ゼロから設計・実装するプロジェクトです。

## 目標

RV32IM 命令セットを段階的に実装し、シングルサイクルCPU から始めて、
最終的にパイプライン化された CPU + SoC を構築します。
現在は 3 段パイプラインに CSR・例外・割り込みを加えたところまで到達しており、次は SDRAM に取り組みます。

## 現在の完成状況

- RV32I の基本演算、即値演算、分岐、ジャンプ、ロード/ストアを実装済み
- RV32M の乗算・除算命令を実装済み (多サイクル: 乗算3サイクル / 除算34サイクル)
- A 拡張 (LR.W / SC.W / AMO*.W) を実装済み ([詳細](#アトミック命令-a-拡張))
- C 拡張 (圧縮命令) を実装済み。C で書いたプログラムが 3 割ほど小さくなる ([詳細](#圧縮命令-c-拡張))
- 2 ハート (デュアルコア) 構成。データバスを共有 ([詳細](#2-つ目のハート-hart-1))
- Scratch RAM と UART TX/RX の MMIO を接続済み
- 3段パイプライン化（フェッチ / デコード+レジスタ読み出し / 実行+書き戻し）
- EX から ID へのフォワーディングでデータハザードを解決
- 命令ROM・データRAM を BSRAM に配置 (ロード時1サイクルストール)
- マシンモードの CSR (Zicsr)・例外・割り込み (タイマ / ソフトウェア / UART受信) を実装
  ([詳細](#csr例外割り込み))
- `sim/` の全テストベンチ (36本) と公式テスト riscv-arch-test (89本) がパスする状態
- Tang Primer 25K で合成・配置配線が通り、2 ハート + VGA・USB キーボードを含む全体で
  50 MHz 制約を満たす (最大 50.492 MHz。[実測値](#実測値-2026-11-28-fpga_topv--othellohex-で合成))
- **実機 (Tang Primer 25K) で動作確認済み**
  - `loop55` : LED[0] のハートビートと LED[1] 点灯 (x1 = 55 到達)
  - `printf_demo` : UART (COM ポート, 115200bps) にシミュレーションと同一の
    出力。`.bss` クリア、`.rodata` の LBU 読み出し、除算器を使う10進変換、
    16進変換、UART RX のエコーまで一通り動作
  - `uart_echo_c` : 起動メッセージのあとエコーループ。1文字ずつ10回、
    および20文字連続 (15ms間隔) を取りこぼしなくエコーすることを確認
  - `multicore_demo` : 2 ハート構成で `ALL OK` まで出力。2 ハート同時のメモリアクセス、
    RAM 上の `.rodata`、ピンポン 1000 往復、AMOADD / LR・SC / スピンロックでの
    共有カウンタ同時更新、コア間割り込みがすべて期待どおり

### 実測値 (2026-11-28, `fpga_top.v` + `othello.hex` で合成)

2 ハート、LED マトリクス、キーマトリクス、USB キーボード、VGA を含む全体の値です
(Gowin EDA V1.9.12.02_SP2)。詳しくは [CPU 仕様書](docs/cpu_spec.md) を参照してください。

| 項目 | 値 |
|:--|:--|
| 最大動作周波数 | 50.492 MHz (制約 50 MHz、セットアップスラック +0.195 ns、違反 0) |
| USB クロック (12 MHz) | 最大 123.873 MHz |
| ホールド | 最小スラック +0.247 ns、違反 0 |
| ロジック (LUT + ALU) | 11,074 / 23,040 (49%) |
| レジスタ | 4,974 / 23,280 (22%) |
| BSRAM | 49 / 56 (88%) |
| DSP | 36% |
| I/O | 54 / 86 (63%) |

最も遅い経路は 2 種類です。

- 命令ROM の出力 → hart 1 の ID (C 展開・デコード・フォワーディング) → `ex_alu_b` (+0.195 ns)
- hart 1 の `ex_alu_op` → アドレス計算 → `board_io` の読み出しデータ (+0.298 ns)

これまでの値:

| 時点 | 最大動作周波数 | 備考 |
|:--|:--|:--|
| 1 ハート (`printf_demo.hex`) | 50.955 MHz (スラック +0.375 ns) | LUT/ALU 3,357 (14%)、BSRAM 36 (65%) |
| 2 ハート、VGA・USB 追加前 (`othello.hex`) | 51.007 MHz (スラック +0.395 ns) | 最も遅い経路は hart 0 の `ex_valid` → バス調停 → ロードデータ → 書き戻し |

> 調停はトラップ判定を待たない `dbus_pend` で行います。トラップ判定
> (割り込み) を通していた当初の版はスラック +0.107 ns でした。

> 合成器は ROM の内容を定数として伝播させるため、使う命令が少ない
> プログラム (`loop55.hex` など) で合成すると CPU がそのプログラム専用に
> 特殊化され、リソースも周波数も実態より良く出ます。設計の素の値を見たい
> ときは `printf_demo.hex` のような命令種の多いプログラムで測ってください。

> C をビルドするときは `-march` を必ず指定してください。圧縮命令も使えるので
> `-march=rv32imac_zicsr -mabi=ilp32` が基本です (`rv32im` でも動きます)。

## 開発ロードマップ

| Phase | 内容 | 状態 |
|:------|:-----|:-----|
| 1 | 開発環境セットアップ & LED点滅 | ✅ |
| 2 | 基本コンポーネント (ALU, レジスタ, デコーダ) | ✅ |
| 3 | シングルサイクルCPU (計算命令のみ) | ✅ |
| 4 | メモリ命令 (Load/Store) 追加 | ✅ |
| 5 | 分岐・ジャンプ追加 (チューリング完全) | ✅ |
| 6 | UART デバッグ環境 | ✅ |
| 7 | M拡張 (多サイクル乗除算) | ✅ |
| 8 | 3段パイプライン化 + フォワーディング | ✅ |
| 9 | CSR / 例外 / 割り込み | ✅ |
| 10+ | SDRAM | 🔧 作業中 |
| 11 | マルチコア (2ハート) + A拡張 | ✅ (実機確認済み。2ハート構成で 50 MHz を満たす) |
| 12 | C拡張 (圧縮命令) | ✅ (実機確認済み。オセロを圧縮命令でビルドして動作) |

## ISA

- **ベース**: RV32I + M / A / C / Zicsr / Zifencei (RV32IMAC_Zicsr_Zifencei)、マシンモードのみ
- **レジスタ**: 32本 × 32ビット (x0 = 常に0)
- **命令長**: 32 ビットと 16 ビット (C拡張)。命令は 2 バイト境界に置ける
- **実装済み命令**: 68 + C拡張 (RV32C のうち浮動小数点以外の全命令)
  - RV32I 40命令: LUI, AUIPC, JAL, JALR, 分岐6, ロード5, ストア3,
    即値演算9, レジスタ間演算10, FENCE, ECALL, EBREAK
  - M拡張 8命令: MUL, MULH, MULHSU, MULHU, DIV, DIVU, REM, REMU
  - A拡張 11命令: LR.W, SC.W, AMOSWAP.W, AMOADD.W, AMOXOR.W, AMOAND.W, AMOOR.W,
    AMOMIN.W, AMOMAX.W, AMOMINU.W, AMOMAXU.W
  - Zicsr 6命令: CSRRW, CSRRS, CSRRC, CSRRWI, CSRRSI, CSRRCI
  - 特権命令: MRET, WFI / Zifencei: FENCE.I
- FENCE / FENCE.I / WFI は何もしない命令として実行します (キャッシュが無く、
  命令ROMは書き換えられないため。WFI を NOP とすることは仕様上許されています)
- 上記以外のエンコーディングはすべて不正命令例外になります

## CSR・例外・割り込み

マシンモード (M-mode) だけの最小構成です。トラップは EX ステージで取り、
EX にある命令を取り消して (レジスタ・メモリ・CSR・MMIO への書き込みはすべて
抑止) `mepc` にその PC を入れ、後続 2 命令を分岐成立時と同じく破棄します。

### CSR

| CSR | 内容 |
|:--|:--|
| `mstatus` | MIE (bit3), MPIE (bit7)。MPP (bit12:11) は常に 11 |
| `misa` | `0x40001105` (RV32IMAC)。書き込みは無視 |
| `mie` / `mip` | MSIE/MSIP (bit3), MTIE/MTIP (bit7), MEIE/MEIP (bit11)。`mip` は読み出し専用で割り込み線の状態を映す |
| `mtvec` | BASE + MODE (0: direct, 1: vectored。vectored では割り込み N を BASE+4N へ) |
| `mscratch` / `mepc` / `mcause` / `mtval` | トラップ用 |
| `mcycle` / `minstret` (+`h`) | 64ビットカウンタ (書き込み可) |
| `cycle` / `time` / `instret` (+`h`) | 読み出し専用。`time` はタイマの `mtime` |
| `mvendorid` / `marchid` / `mimpid` | すべて 0 |
| `mhartid` | ハート番号 (0 / 1。`rv_core` の `HART_ID` パラメータ) |

未実装の CSR へのアクセスと、読み出し専用 CSR への書き込みは不正命令例外です。

### 例外 (`mcause`)

| コード | 例外 | `mtval` |
|:--|:--|:--|
| 1 | 命令アクセスフォールト (命令ROM 0x0000_0000-0x0000_7FFF の外をフェッチ) | PC |
| 2 | 不正命令 | 命令そのもの |
| 3 | EBREAK | EBREAK の PC |
| 4 / 6 | ロード / ストアのアドレス非整列 | アクセスアドレス |
| 11 | ECALL | 0 |

ロード・ストアのアクセスフォールト (未実装アドレスへのアクセス) は実装していません。
C 拡張があるので分岐・ジャンプ先は常に 2 バイト境界になり、命令アドレス非整列例外 (0) は起きません。
16 ビット命令の不正命令例外では、`mtval` はその 16 ビット (上位は 0) です。

### 割り込み (`mcause` bit31 = 1)

| コード | 割り込み | 要因 / 解除方法 |
|:--|:--|:--|
| 11 | マシン外部 | UART に受信データがある間。UART RX データの読み出しで解除 |
| 3 | マシンソフトウェア | `msip` = 1 の間。`msip` に 0 を書いて解除 |
| 7 | マシンタイマ | `mtime >= mtimecmp` の間。`mtimecmp` を先へ進めて解除 |

優先順位は外部 > ソフトウェア > タイマ (仕様どおり)。割り込みは命令が EX に入った
最初のサイクルでだけ受け付け、ロードの読み出しや乗除算が始まった命令は完了させて
から次の命令で受け付けます (UART RX データの読み出しのような副作用を失わないため)。

### タイマ (MMIO, ワードアクセスのみ)

ハートごとに 32 バイトのブロックを持ち、ハート h のブロックは `0x8000_0100 + 0x20*h` です
(最大 8 ハート)。ハート 0 のブロックは従来のタイマと同じアドレスなので、既存のプログラムは
そのまま動きます。

| オフセット | レジスタ |
|:--|:--|
| `+0x00` | `msip` (bit0)。そのハートのソフトウェア割り込み |
| `+0x08` / `+0x0C` | `mtimecmp` 下位 / 上位。そのハートのタイマ割り込み |
| `+0x10` / `+0x14` | `mtime` 下位 / 上位。全ハート共通のカウンタで、どのブロックからも読み書きできる |

どのハートもすべてのブロックに書き込めるので、他のハートの `msip` を 1 にすれば
そのハートに割り込みをかけられます (コア間割り込み)。`csr.h` の `send_ipi()` /
`timer_set_cmp_of()` が使えます (`timer_set_cmp()` は自分のハートの `mtimecmp` を設定します)。

`mtime` は `cpu_top` の `TIMER_DIV` クロック (既定 50) ごとに 1 進むので、
50 MHz ではマイクロ秒カウンタになります。`mtimecmp` のリセット値は全ビット 1 です。

### C から使う

`examples/csr.h` に CSR アクセス用マクロ (`read_csr` / `write_csr` / `set_csr` /
`clear_csr`)、定数、タイマ操作関数があります。トラップハンドラは GCC の
`__attribute__((interrupt("machine")))` を付けた普通の C 関数で書けます
(使用レジスタの退避と `mret` をコンパイラが生成します)。使用例は
`examples/trap_demo.c` を参照してください。

```c
void __attribute__((interrupt("machine"))) trap_handler(void) { ... }
write_csr(mtvec, (unsigned int)trap_handler);
set_csr(mie, MIE_MTIE);
set_csr(mstatus, MSTATUS_MIE);
```

> リセット直後の `mtvec` は 0 なので、ハンドラを設定する前にトラップが起きると
> リセットベクタ (0番地) に戻ってプログラムが最初からやり直しになります。

## コアと SoC の構成

CPU は「ハート」と「SoC」に分かれています。

- `rv_core.v` : ハート 1 個分 (3段パイプライン・乗除算器・CSR)。メモリや周辺は持たず、
  命令フェッチポートとデータバスだけで外とつながる
- `cpu_top.v` : SoC。ハート (`NUM_HARTS` = 1 または 2)・命令ROM・データRAM・UART・タイマを持ち、
  データバスの調停とアドレスデコードを行う。ポートは従来の `cpu_top` と同じ。
  `fpga_top` は `NUM_HARTS` = 2 で使う

### データバス

ハートは EX ステージから 1 度に 1 つの要求を出し、完了するまで
`dbus_addr` / `dbus_wdata` / `dbus_we` / `dbus_funct3` を保持します。

| 信号 | 向き | 意味 |
|:--|:--|:--|
| `dbus_req` | ハート→SoC | ロード/ストアが受け付け待ち |
| `dbus_gnt` | SoC→ハート | 次のクロックで要求を受け付ける。ストアはこれで完了 |
| `dbus_rvalid` / `dbus_rdata` | SoC→ハート | 受け付けたロードのデータ (サイズ・符号拡張済み) |

データバスは 2 つのハートで共有します。全スレーブが固定 1 サイクルで答えるので、
受け付けは 1 サイクルに 1 要求、ロードはデータを返し終わるまでバスを占有します
(ストア 1 サイクル / ロード 2 サイクルで、1 ハートのときと同じ)。同時に要求が来たときは
前回受け付けなかった側を優先します (ラウンドロビン)。キャッシュがなく、各ハートのアクセスは
プログラム順に行われるので、メモリは逐次一貫です (FENCE は不要)。

`cpu_top` の `BUS_STRESS` パラメータ (シミュレーション専用) を 1 にすると、`dbus_gnt` と
`dbus_rvalid` が擬似乱数で待たされます。`sim/tb_bus_stress.v` はこの状態で `trap_test.hex` を
実行し、ハートが待ちサイクルに依存しないことを確認します。

### 2 つ目のハート (hart 1)

- hart 1 はリセットされたまま待機し、hart 0 が `0x8000_0200` (ハート起動レジスタ) の bit1 に
  1 を書くと 0 番地から動き出します (bit1 を 0 に戻すと再びリセット)。bit0 (hart 0) は常に 1
- 命令ROM は 2 ポートで、ポート A が hart 0 のフェッチ用です。ポート B は hart 1 を起動するまでは
  従来どおり `.rodata` の読み出しに使い、起動後は hart 1 のフェッチ用に切り替わります。
  **hart 1 の動作中は ROM からのデータ読み出しが 0 になる**ので、hart 1 を使うプログラムは
  `tools/link_mp.ld` でリンクして `.rodata` を RAM に置きます (起動時に `crt0.S` がコピー)
- hart 1 を起動しないプログラムは、2 ハート構成でも 1 ハートのときと完全に同じに動きます
- `crt0.S` は `mhartid` が 0 以外なら初期化を飛ばし、hart 0 のスタックの
  `__hart_stack_size` (既定 4 KB) 下に自分のスタックを置いて `hart_main(hartid)` を呼びます
- UART 受信割り込みは hart 0 にだけ届きます。タイマとソフトウェア割り込みはハートごとです
- 両方のハートが書き込む変数は、アトミック命令 (下記) で更新します

```c
#include "mp.h"

void hart_main(unsigned int hartid) {   // hart 1 はここから
    ...
}

int main(void) {                        // hart 0
    hart_start(1);
    ...
}
```

`examples/multicore_demo.c` が使用例です。2 ハートの同時メモリアクセス、RAM 上の `.rodata`、
ハート間のピンポン 1000 往復、共有カウンタの同時更新 (AMOADD / LR・SC / AMOSWAP の
スピンロック)、コア間割り込みを自己検査し、`sim/tb_multicore.v` で確認しています。

### オセロ (`examples/othello_embedded`)

8x8 のマトリクスキーボードか USB キーボードで石を置き、盤面は UART・LED マトリクス・VGA モニタに出ます。

VGA (640x480, `src/vga_board.v`) には、盤面の上に置ける場所 (黄色の点) と直前の手 (赤い点) を描き、
盤の周りに文字で状況を出します: 盤の上に a-h、左に 1-8 の座標、左に両者の石数と手番 (`>`)・
対局の設定・そのレベルの成績 (対戦数・勝ち・負け・引き分け・勝率)、右に直前の手と AI の読んだ深さ・時間、最下行に「Your move」などの案内。
色の呼び方が赤・緑なら石を赤と緑で (緑の石が見えるように盤は青)、黒・白なら黒と白で描きます
(赤・緑では直前の手の点は白)。メニューは盤を消して画面全体に文字で出します。
文字は 80x30 字 (8x16 ドット、font8x8 を縦に 2 倍。パブリックドメイン) で、CPU が `examples/vga.h` の
関数でテキスト RAM に書きます (レジスタは `board_io.v` の先頭を参照)。
UART の盤面は、色の呼び方が赤・緑なら R・G (置ける場所は 〇)、黒・白なら ●・○ (置ける場所は △) で
表示します。●○△ は日本語設定の Tera Term などで全角幅になる記号で、半角幅で表示される端末では
マス目がずれます (Tera Term では Ambiguous width (曖昧幅) を 2 にします)。
対局の前に毎回メニューが出ます (マトリクスのキー 1-12、USB キーボードの F1-F12 か数字キー 1-9・0)。

| キー | 内容 |
|:--|:--|
| 1-6 | AI と対戦 (レベル 1 接待 / 2 Easy / 3 Medium / 4 Hard / 5 Expert / 6 Expert を 1 ハートで) |
| 7 | 人対人 (同じキーボードで交互に打つ) |
| 8 | AI 対戦で先手 / 後手を切り替え |
| 9 | 色の呼び方を 赤・緑 / 黒・白 で切り替え (UART と VGA の表示。LED マトリクスの色は変わらない) |
| 10 | レベル 5・6 の 1 手の持ち時間を 1 / 3 / 10 / 30 / 50 秒で切り替え (リセット後は 3 秒) |
| 11 | PC と UART で対戦 (RUP。[下記](#pc-と-uart-で対戦-rup-v02)) |
| 12 | PC と対戦するときのレベルを 1-6 で切り替え (リセット後は 5 Expert) |

8-10・12 は切り替えてメニューを出し直します。それ以外のキーは表示中の設定で始めます。先手は常に赤 (黒) です。
AI 対戦の勝敗はレベルごとに集計され、リセットしても電源を切るまで残ります。

レベル 5・6 は持ち時間制です (`find_best_move_timed`)。深さ 1, 2, 3, ... と読み進め (反復深化)、
持ち時間が来たら打ち切って、読み切った最後の深さの最善手を打ちます。前の深さの最善手を次の深さで
最初に読むので枝刈りがよく効き、残りの空きマスまで読めたら (終局まで読み切ったら) そこで止めます。
時間切れになった深さも、最初の手 (前の深さの最善手) を読み終えていれば、それまでに読み終えた手の中の
最善手を使います (表示は `depth 5+`。前の深さより良い手が見つかればその手に変わる)。持ち時間の半分を
使ったら次の深さには進みません。AI の手ごとに読み切った深さと時間を表示します。
同じ持ち時間なら 2 ハートのレベル 5 の方が深く読めます。

評価関数と探索は整数で計算します (重みは `eval_weights.h` を 1024 倍して丸めた `eval_weights_int.h`。
`gen_eval_int.py` で生成)。この CPU に浮動小数点は無く、`double` はソフトウェアで計算されていたためです。
あわせて合法手生成・石数え・開放度・確定石をビット演算にし、末端の 1 つ手前では評価値による並べ替えを
省きました。CPU 上 (1 ハート) のサイクル数:

| | 以前 | 現在 |
|:--|:--|:--|
| 評価 1 回 | 11,299 | 2,597 |
| 探索 1 ノード | 約 39,000 | 約 4,400 (約 8.8 倍) |

選ぶ手は `double` 版と 1 万局面で 100% 一致し、強さは変わりません。

#### PC と UART で対戦 (RUP v0.2)

自作 CPU 向けのリバーシ UART プロトコル
[Reversi UART Protocol (RUP) ドラフト v0.2](https://github.com/tommie-jp/reversi-uart-protocol)
に対応しています (`rup.c` / `rup.h`)。PC の対局プログラム (tommieChat の Web Serial、
`tools/rup_test.py` など) が相手の手を送り、AI が自分の手を返します。

- 115200 bps、8N1、フロー制御なし。行末は CR LF だけです
- メニューでキー 11 を押すか、PC から `SB` / `SW` (または `BO`) が届くと PC 対戦モードになります。
  `SB` / `SW` はどの画面で届いても受け付けます: メニュー、終局画面、人との対局中 (その対局は
  打ち切り、成績に数えない)。AI の思考中に届いたときは、AI が打ち終えてから切り替わります。
  PC 対戦モードでないときに届いた `MO` / `PA` / `EB` などは何も返さずに捨てます
- PC 対戦モードでは UART にプロトコルの行しか出さず、盤面は VGA と LED マトリクスに出ます。AI はキー 12 のレベル (リセット後は 5 Expert) とキー 10 の持ち時間で打ちます
- 終局 (`EB` / `EW` / `ED`) のあとは次の `SB` / `SW` を待ちます。対局していないときに
  キーを押すとメニューに戻ります。PC 対戦の勝敗は成績に数えません
- `PI` / `VE` / `CA` には、メニューや人との対局中、AI の思考中も含めていつでもすぐ答えます。
  メニューや盤面を UART に出している途中に届いたときは、その行をいったん改行で終えてから答えるので、
  `+PI` が表示の行に混ざりません (続きの表示は次の行になる)

| 受信 | 応答・動作 |
|:--|:--|
| `PI` / `VE` / `CA` | `+PI` / `+VE02RV32-Tang25K` / `+CA SB SW MO PA BO EB EW ED PI VE CA` |
| `SB` / `SW` | 新しい対局。AI は黒 (`SB`、すぐ `MOxx` か `PA` を返す) / 白 (`SW`) |
| `MOxx` | PC の手。AI が `MOxx` か、置ける所がなければ `PA` を返す |
| `PA` | PC のパス。AI が手を返す |
| `BO` + 64 文字 | 次の `SB` / `SW` をその局面から始める (対局中でも受け付ける。間にほかの行が来たら捨てる)。`RS` を送った直後なら、その場で盤面を置き換える |
| `EB` / `EW` / `ED` | 終局 (PC の判定)。待機に戻る |
| 空行、`X` で始まる行 | 何も返さず捨てる (拡張コマンドは無し) |

規則に合わない行には `-NN` を 1 回返し、次の行から普通に受けます: `-01` 未知のコマンド、
`-02` 小文字のコマンド、`-03` CR LF でない行末、`-04` `MO` の座標の書式違反、`-07` 使えない
バイト、`-00` 引数や長さの違反など。状態に合わない行は次のように扱います (仕様では未確定か任意の部分)。

- 相手の手番でないときの `MO` / `PA`: `-06` を返して捨てる
- 盤面上で合法でない `MO`: 盤面がずれているので `RS` (再同期の要求、仕様 13.1) を送る。PC が送ってくる
  `BO` で盤面を置き換え、送り直される `MO` を受ける。`BO` がすでにその手を含んでいる (そのマスに PC の石が
  ある) ときは、打った後の盤面とみなす (tommieChat は今の盤面を送るため)。`RS` を 3 回続けても直らなければ `-05` を返す
- 対局の途中から入り直した PC (tommieChat でページを読み込み直したときなど) は `BO` と `SB` / `SW` を
  送り直す: 前の対局の途中でも `BO` を受け付け、その局面から新しい対局を始める
- 対局中の `SB` / `SW`: 今の対局を捨てて新しい対局を始める (PC が再起動した場合など)
- 合法手がある PC の `PA`: 審判は PC なので、そのまま受け入れる
- 双方とも置けない局面で AI の番になったとき (PC が最後の手を打ったとき): `PA` は送らず、PC の `EB` / `EW` / `ED` を待つ

受信は UART 受信割り込み (hart 0) で 1 バイトずつ取り込み、行に組み立てます
(`uart_rx.v` は 1 バイトしか溜められないため)。送信を待つ間も受信を取り込むので、
長い行を送っている最中や AI の思考中に届いた行も落としません。AI の思考中に届いた
`PI` / `VE` / `CA` には、割り込みの中ですぐ答えます (PC は `+PI` を 1 秒待ちます)。
割り込みの応答と `MOxx` などの送信は、どちらも割り込みを止めて 1 行ずつ送るので、行の途中に
ほかの行が混ざることはありません。

PC の対局プログラムは既定で着手を 30 秒待ちます。持ち時間を 30 秒・50 秒にすると
越えることがあるので、PC 側の着手タイムアウトも延ばしてください。

`sim/tb_othello_rup.v` がシミュレーションで確かめます (問い合わせとエラー応答、`SB` からの初手、
`BO` で作った局面での唯一の応手・パス、対局中の `BO`、`RS` による再同期、思考中の `PI`、人との対局中の `SB`)。実機では `tools/rup_test.py`
(pyserial) が PC 役になり、ランダムな合法手で対局しながら AI の手の合法性と、思考中の
`+PI` が 1 秒以内に返ることを確かめます。

```bash
pip install pyserial
python tools/rup_test.py COM5 --games 4            # Linux なら /dev/ttyUSB1 など
```

#### PC 版 (`othello_ai_c/othello_AI/othello.exe`)

同じエンジン (`othello.c` / `evaluate.c` / `search.c`) と同じ遊び方を Windows の
ウィンドウで遊べます (`examples/othello_embedded/othello_win32.c`)。ダブルクリックで
起動し、追加のインストールは要りません。

- 対戦: レベル 1-6 (FPGA 版と同じ) / 二人対戦、先手・後手、
  持ち時間 1・3・10・30・50 秒 (レベル 5, 6)。石は黒・白 (赤・緑の呼び名はなし)
- 置ける場所は黄色の点、直前の手は赤い点で示し、
  AI の手の深さ・ノード数・時間・評価値を表示
- 起動してからの AI 戦の成績 (レベルごとの対戦数・勝ち・負け・引き分け・勝率) を
  盤の上に表示。「成績一覧」で全レベルを表示 (二人対戦と途中でやめた対局は数えない)
- ハート 1 の代わりにスレッドを 1 本使います (レベル 4, 5 は 2 スレッド)。
  PC は速いので、同じ持ち時間でも FPGA 版よりずっと深く読みます

作り直すには `othello_ai_c/othello_AI/build.bat` を実行します (MinGW-w64 の gcc)。

### オセロ AI の並列探索

`examples/othello_embedded` のオセロ AI は、レベル 4 (Hard) と 5 (Expert) の探索を
2 つのハートで分担します (`search.c`)。

- 方式は YBW (Young Brothers Wait)。hart 0 がルートから最初の手 (PV) をたどり、
  各 PV ノードで最初の手を読み終えたら、残りの手を hart 1 と 1 手ずつ取り合います
  (取り合いは AMOADD、最善値の更新は AMOSWAP のスピンロック)
- 選ぶ手と評価値は 1 ハートのときと同じです。違うのはノード数と時間だけ
- レベル 6 (Expert, 1 hart) は同じ探索を hart 0 だけで行います。AI の手ごとに
  探索時間を表示するので、5 と 6 で速さを比べられます

| 確認 | 内容 |
|:--|:--|
| `search_check.c` (PC 上) | ランダム対局 30 局 (1800 局面) で、深さ 2・4・5 のどれでも 1 ハートと 2 ハートの手と評価値が全局面で一致。2 スレッドで約 1.6〜1.7 倍 |
| `search_bench.c` (`sim/tb_othello_mp.v`) | CPU 上 (深さ 2、3 局面) で手が一致し、1 ハート 6.00 M サイクル / 2 ハート 3.75 M サイクル (1.59 倍)。深さ 3 では 1.8 倍 |
| 実機 | 中盤の 1 手で、レベル 6 が 752 ノード 1.217 s、レベル 5 が 730 ノード 0.732 s (約 1.66 倍。待ちループ修正前の版) |

速度が 2 倍に届かないのは、最初の手を hart 0 だけで読む間は hart 1 が手持ち無沙汰になることと、
データバスが 2 ハートで 1 本であることによります。待ちループでは共有変数を読み直す前に nop を
挟み、待っている側がバスを使い続けないようにしています。

### アトミック命令 (A 拡張)

LR.W / SC.W / AMO*.W はハートからは「操作つきのロード」として 1 回だけバスに出し、
SoC (`cpu_top.v`) が読み出し・演算・書き込みをバスを占有したまま実行します。
その間は他のハートのアクセスが入らないので、AMO は不可分です。

| 命令 | サイクル数 (待ちなし) | 動作 |
|:--|:--|:--|
| LR.W | 2 (ロードと同じ) | 読み出し、そのハートの予約をそのワードに設定 |
| SC.W | 4 | 予約が有効なら書き込んで rd = 0、無効なら書かずに rd = 1。どちらでも予約は消える |
| AMO*.W | 4 | 旧値を rd に返し、演算結果を書き込む |

- 予約はハートごとに 1 ワード単位です。もう一方のハートがそのワードに書き込むと消えます
- `aq` / `rl` ビットは何もしません (メモリが逐次一貫のため)
- 非整列アドレスは LR がロード非整列例外 (4)、SC / AMO がストア非整列例外 (6)
- C からは GCC の `__atomic_*` 組み込み関数がそのまま使えます (`-march=rv32ima_zicsr`)
- `sim/amo_test.S` (`sim/tb_amo.v`) が全命令の動作と予約の規則を自己検査します

### 圧縮命令 (C 拡張)

16 ビット命令はデコードの前に `src/rvc_expand.v` で同じ意味の 32 ビット命令に展開するので、
デコーダ以降は RV32IMA のままです。

- 命令ROM は 32 ビット単位で読みます。命令は 2 バイト境界にあり、32 ビット命令が
  ワードをまたぐこともあるので、ハートのフェッチ部が前のワードの上位 16 ビットを
  1 つ保持して命令を組み立てます (`rv_core.v` の IF ステージ)
- 速度への影響: 上位 16 ビットに置かれた 16 ビット命令の次は ROM のワードを待たないので
  遅れはありません。ジャンプ直後に、ワードの上位 16 ビットから始まる 32 ビット命令に
  当たったときだけ 1 サイクル余分にかかります
- JAL / JALR のリンク先は 16 ビット命令なら PC+2。`mepc` は bit 1 まで保持します
- C で使うときは `-march=rv32imac_zicsr` (アトミック命令・CSR を使わないなら `rv32imc`) を指定します
- `-march=rv32ima` には対応する libgcc が無く、乗算命令を使わない `rv32ia` 版が選ばれます
  (`double` の演算などがソフトウェア乗算 `__mulsi3` になる)。`rv32imac` なら乗算命令を使う版になり、
  オセロの探索は約 27% 速くなりました。`gcc -march=... -print-libgcc-file-name` で確認できます
- `rvc_expand.v` は 16 ビットの全 49152 エンコーディングについて、GNU objdump / as による展開と
  一致することを確認済み (違いは C.MV を仕様どおり ADD に展開する点と、予約エンコーディングを
  不正命令にする点だけ)。公式テストの rv32i_m/C 27 本もパスします

## ディレクトリ構成

```
RISC_V_fpga/
├── src/                      # Verilog ソース
│   ├── riscv_defines.vh      # 共通定義 (唯一の定義元。sim からは -I src で参照)
│   ├── fpga_top.v            # FPGA トップ (CPU + board_io + LED表示)
│   ├── cpu_top.v             # CPU (SoC): ハート + 命令ROM・データRAM・UART・タイマ
│   ├── rv_core.v             # ハート本体 (3段パイプライン + CSR)。メモリとはバスで接続
│   ├── rvc_expand.v          # 圧縮命令 (C 拡張) を 32 ビット命令に展開
│   ├── instruction_memory.v  # 命令ROM 32KB (BSRAM, $readmemh で初期化)
│   ├── instruction_decoder.v # デコーダ
│   ├── control_unit.v        # PC選択・ALU入力A選択
│   ├── imm_gen.v             # 即値生成
│   ├── register_file.v       # レジスタファイル
│   ├── alu.v                 # ALU
│   ├── multiplier.v          # 多サイクル乗算器 (3サイクル)
│   ├── divider.v             # 多サイクル除算器 (34サイクル)
│   ├── csr_file.v            # CSR・トラップ状態・カウンタ
│   ├── timer.v               # マシンタイマ / ソフトウェア割り込み (mtime, mtimecmp, msip)
│   ├── data_memory.v         # データRAM 32KB (BSRAM)
│   ├── uart_tx.v / uart_rx.v # UART (115200bps)
│   ├── board_io.v            # LED / ボタン / キーボード / VGA の MMIO
│   ├── vga_board.v           # VGA 640x480: オセロ盤 + 80x30 字のテキスト (vga_font.hex)
│   ├── blinky.v              # LED点滅テスト (Phase 1)
│   └── uart_*.s / uart_*.hex # 手書きアセンブリのテストプログラム
├── sim/                      # テストベンチ (36本, tb_*.v)
│   ├── trap_test.S / .hex    # tb_trap.v 用の CSR・例外・割り込み自己検査プログラム
│   ├── amo_test.S / .hex     # tb_amo.v 用のアトミック命令自己検査プログラム
│   └── arch_test/            # 公式テスト riscv-arch-test の実行環境 (下記)
├── examples/                 # C / アセンブリのサンプルとビルド済み hex
│   ├── uart.h                # UART MMIO ヘルパ
│   ├── csr.h                 # CSR アクセス・トラップ定数・タイマ操作
│   ├── mp.h                  # 2 つ目のハートの起動・停止
│   ├── multicore_demo.c      # 2 ハートのデモ
│   ├── othello_embedded/     # オセロ AI (8x8 キー・USB キーボード・UART。探索は 2 ハート。RUP で PC と対戦)
│   ├── loop55.c / loop55.S   # 1+2+...+10 = 55 を LED で確認
│   ├── button_led.c          # ボタンで LED を切り替え
│   ├── uart_echo_c.c         # UART エコー
│   ├── printf_demo.c         # 10進/16進表示、.bss/.rodata、UART RX の総合デモ
│   └── trap_demo.c           # 例外・タイマ割り込み・UART受信割り込みのデモ
├── tools/
│   ├── crt0.S                # スタートアップ (.data コピー, .bss クリア, hart 1 の入口)
│   ├── link.ld               # リンカスクリプト (ROM 32KB / RAM 32KB)
│   ├── link_mp.ld            # hart 1 を使うプログラム用 (.rodata を RAM に置く)
│   ├── bin2hex.py            # 生バイナリ -> $readmemh 用 hex
│   ├── assemble_uart_*.py    # src/uart_*.hex を生成する手動アセンブラ
│   ├── install_riscv_toolchain.ps1 # ツールチェーン検出・導入案内
│   ├── program.ps1           # 実機書き込み (SRAM / SPIフラッシュ)
│   ├── rup_test.py           # RUP v0.2 の PC 役 (pyserial)。オセロ AI と対局して確認
│   └── uart_monitor.ps1      # UART 受信・対話モニタ
├── constraints/              # FPGA制約ファイル
│   ├── tang_primer_25k.cst   # ピン制約
│   └── timing.sdc            # タイミング制約
├── gowin_project/            # Gowin EDA プロジェクト
├── build.tcl                 # 合成・配置配線スクリプト (gw_sh 用)
├── othello_ai_c/             # オセロAI (PC向けC実装。CPU 版は examples/othello_embedded)
└── README.md
```

## ターゲットボード

- **FPGA**: Sipeed Tang Primer 25K (Gowin GW5A-LV25MG121NC1/I0)
- **LUT4**: 23,040
- **FF**: 23,040
- **B-SRAM**: 1,008 Kbits (56ブロック)
- **乗算器**: 28 (18×18)
- **クロック**: 50 MHz

## シミュレーション実行方法

### Icarus Verilog を使用する場合

テストベンチは hex を `examples/` や `src/` からの相対パスで読むので、
**リポジトリのルートで**実行してください。

```bash
# ALU 単体テスト
iverilog -I src -o sim/tb_alu.out sim/tb_alu.v src/alu.v
vvp sim/tb_alu.out

# CPU を含むテストは src/*.v をまとめて渡すのが簡単
iverilog -I src -o sim/tb_printf_demo.out sim/tb_printf_demo.v src/*.v
vvp sim/tb_printf_demo.out

# ボード全体 (fpga_top) のテストは USB ホストと PLL のモデルも渡す
# (tb_fpga_top.v、tb_othello_*.v)
iverilog -I src -o sim/tb_othello_rup.out sim/tb_othello_rup.v src/*.v \
  src/usb_hid_host/*.v sim/models/gowin_pll_usb.v
vvp sim/tb_othello_rup.out
```

全テストベンチを一括実行する場合:

```powershell
# PowerShell
Get-ChildItem sim\tb_*.v | ForEach-Object {
    $out = "sim\$($_.BaseName).out"
    iverilog -I src -o $out $_.FullName (Get-ChildItem src\*.v).FullName `
        (Get-ChildItem src\usb_hid_host\*.v).FullName sim\models\gowin_pll_usb.v
    vvp -n $out
}
```

```bash
# bash
for tb in sim/tb_*.v; do
    out=sim/$(basename "$tb" .v).out
    iverilog -I src -o "$out" "$tb" src/*.v src/usb_hid_host/*.v \
      sim/models/gowin_pll_usb.v && vvp -n "$out"
done
```

`tb_othello_boot.v` は起動時の UART 出力を見るためのデバッグ用で、合否を出しません
(200 ms で `TIMEOUT` と出て終わるのが正常)。

C プログラムをビルドして CPU で動かす手順は
「RISC-V ツールチェーン導入手順」の「5. ビルドして使う」を参照してください。

### 公式テスト (riscv-arch-test)

RISC-V International の適合性テスト
[riscv-arch-test](https://github.com/riscv-non-isa/riscv-arch-test) の
rv32i_m/I・M・C・privilege を Icarus で流せます。期待値ファイルが同梱されている
最後の版 2.7.4 を使います (それ以降は Sail モデルで期待値を生成する方式)。
必要なのは riscv64-unknown-elf-gcc、iverilog、Python 3 です。

```bash
git clone --depth 1 --branch 2.7.4 https://github.com/riscv-non-isa/riscv-arch-test.git ../riscv-arch-test
python3 sim/arch_test/run_arch_test.py ../riscv-arch-test          # 全 89 本
python3 sim/arch_test/run_arch_test.py ../riscv-arch-test add-01   # 一部だけ
```

各テストを 1 ハートの `cpu_top` (`sim/arch_test/tb_arch_test.v`) で動かし、
データRAM に残ったシグネチャを期待値と 1 ワードずつ比べます。現状は 89 本すべて PASS です。
実行環境の決め事は次のとおりです。

- 分岐命令のテストと jal-01 は 200 KB を超えて ROM (32 KB) に入らないので、
  テストケースを ROM に入る塊に分けて順に実行し、塊ごとに期待値と比べます。
  jal-01 の 3 ケースは単独でも数百 KB 先へ跳ぶため実行できず、結果にその数を出します。
- 各テストは `RVTEST_ISA` の ISA (+ Zicsr) でビルドします (期待値もそうして作られています)。
  I・M・privilege は 32 ビット命令だけ、C は圧縮命令を含むコードになります。
- Zifencei は対象外です (命令を書き換えて実行するテストで、命令は ROM からしか取れないため)。
- A 拡張のテストは 2.7.4 にないので、`sim/tb_amo.v` と `examples/multicore_demo.c` で確認しています。

### 波形表示

```bash
gtkwave <filename>.vcd
```

## RISC-V ツールチェーン導入手順 (Windows)

既に Gowin EDA、Icarus Verilog、GTKWave は導入済みである前提で、
C 言語プログラムを実行するために必要な追加ツールは RISC-V クロスコンパイラです。

### 1. 追加で必要なもの

- `<prefix>-gcc`
- `<prefix>-objcopy`
- `<prefix>-objdump`

`<prefix>` は配布元によって異なり、**どちらでも本プロジェクトはビルドできます**。

| 配布元 | 接頭辞 |
|:--|:--|
| xPack (xpm で導入) | `riscv-none-elf-` |
| SiFive / crosstool-NG 系 | `riscv64-unknown-elf-` |

本 README のコマンド例は `riscv64-unknown-elf-` で書いていますが、
xPack を使っている場合は `riscv-none-elf-` に読み替えてください。

### 2. 導入方法

xPack 版が最も手軽です (Node.js が必要)。

```powershell
npm install --global xpm
xpm install --global @xpack-dev-tools/riscv-none-elf-gcc@latest
```

導入先 (`%APPDATA%\xPacks\@xpack-dev-tools\riscv-none-elf-gcc\<version>\.content\bin`)
を PATH に追加します。prebuilt を手で展開する場合は、その `bin` を PATH に追加してください。

> `winget` に RISC-V の bare-metal GCC パッケージは存在しません。`winget install`
> で入れようとしても失敗します。

### 3. 動作確認

PowerShell で次を実行します (接頭辞は導入したものに合わせてください)。

```powershell
riscv-none-elf-gcc --version
riscv-none-elf-objcopy --version
riscv-none-elf-objdump --version
```

3 つとも表示されれば導入成功です。

### 4. 自動インストールスクリプト

このリポジトリには、Windows 向けの支援スクリプトがあります。

```powershell
# 1) リポジトリのルートへ移動
#    ※ ここは実際の保存先に置き換えてください
#      例: C:\Users\yourname\Documents\RISC_V_fpga
Set-Location -Path "C:\path\to\RISC_V_fpga"

# 2) スクリプトを実行
powershell -ExecutionPolicy Bypass -File ".\tools\install_riscv_toolchain.ps1"
```

このスクリプトは 2 つの接頭辞 (`riscv-none-elf-` / `riscv64-unknown-elf-`) の両方を
PATH と xPack の既定インストール先から探し、見つからなければ `xpm` での導入を案内します。
PATH への追加コマンドもそのまま貼り付けられる形で表示します。

> もし PowerShell で `Set-Location` の引数が連結してエラーになる場合は、**各コマンドを別行で実行**してください。  
> さらに、`C:\path\to\RISC_V_fpga` の部分は **実際のリポジトリの保存場所** に置き換えてください。  
> そのうえで `-File` のパスエラーが出る場合は、**絶対パス**で実行してください。  
> 例: `powershell -ExecutionPolicy Bypass -File "C:\Users\yourname\Documents\RISC_V_fpga\tools\install_riscv_toolchain.ps1"`
>
> インストール後は **PowerShell を一度閉じて再度開く** か、`where.exe riscv-none-elf-gcc` で確認してください。

### 5. ビルドして使う

サンプルは 6 本あります。

- `examples/loop55.S`: 1 から 10 までの加算結果 55 を LED で確認するサンプル (`loop55.c` は参考用)
- `examples/button_led.c`: `user_btn` で `led[1]` を切り替える MMIO サンプル
- `examples/uart_echo_c.c`: 起動メッセージのあと UART 受信文字をエコーするサンプル
- `examples/printf_demo.c`: 10進/16進表示、`.bss` / `.rodata`、UART RX まで確認する総合デモ
- `examples/trap_demo.c`: ECALL と不正命令の例外、500ms ごとのタイマ割り込み (LED[1] 点滅)、
  UART 受信割り込みのデモ
- `examples/multicore_demo.c`: 2 ハートのデモ (`tools/link_mp.ld` でリンク)

> **`-march` と `-mabi=ilp32` は必ず指定してください。** 本 CPU は RV32IMAC なので
> `rv32im` でも `rv32imac` でも動きます。CSR を使うコードは `_zicsr`、アトミック命令を
> 使うコードは `a` が必要です (例: `-march=rv32imac_zicsr`)。浮動小数点命令 (F/D) は
> 実装していないので、それを含む multilib を選ばないようにします。
>
> `objcopy` に `-j` は付けないでください。`.data` の初期値は ROM 側 (LMA) に
> 置かれており、`-j .text -j .rodata` で絞ると初期値つきグローバル変数が
> hex から丸ごと落ちます。

```powershell
# loop55 (アセンブリ版が正。C 版は -O2 でループが消え x1 = 55 にならない)
riscv64-unknown-elf-gcc -march=rv32im -mabi=ilp32 -nostdlib -nostartfiles -Ttext=0 \
  examples/loop55.S -o examples/loop55.elf
riscv64-unknown-elf-objcopy -O binary examples/loop55.elf examples/loop55.bin
python tools/bin2hex.py examples/loop55.bin > examples/loop55.hex

# button_led
riscv64-unknown-elf-gcc -march=rv32im -mabi=ilp32 -O2 -nostdlib -nostartfiles -T tools/link.ld \
  tools/crt0.S examples/button_led.c -o examples/button_led.elf
riscv64-unknown-elf-objcopy -O binary examples/button_led.elf examples/button_led.bin
python tools/bin2hex.py examples/button_led.bin > examples/button_led.hex

# uart_echo_c (UART エコー。uart.h を拾うため examples/ を include パスに追加)
riscv64-unknown-elf-gcc -march=rv32im -mabi=ilp32 -O2 -nostdlib -nostartfiles -I examples -T tools/link.ld \
  tools/crt0.S examples/uart_echo_c.c -o examples/uart_echo_c.elf
riscv64-unknown-elf-objcopy -O binary examples/uart_echo_c.elf examples/uart_echo_c.bin
python tools/bin2hex.py examples/uart_echo_c.bin > examples/uart_echo_c.hex

# printf_demo (同じく uart.h を使う)
riscv64-unknown-elf-gcc -march=rv32im -mabi=ilp32 -O2 -nostdlib -nostartfiles -I examples -T tools/link.ld \
  tools/crt0.S examples/printf_demo.c -o examples/printf_demo.elf
riscv64-unknown-elf-objcopy -O binary examples/printf_demo.elf examples/printf_demo.bin
python tools/bin2hex.py examples/printf_demo.bin > examples/printf_demo.hex

# trap_demo (CSR 命令を使うので -march に _zicsr が必要)
riscv64-unknown-elf-gcc -march=rv32im_zicsr -mabi=ilp32 -O2 -nostdlib -nostartfiles -I examples -T tools/link.ld \
  tools/crt0.S examples/trap_demo.c -o examples/trap_demo.elf
riscv64-unknown-elf-objcopy -O binary examples/trap_demo.elf examples/trap_demo.bin
python tools/bin2hex.py examples/trap_demo.bin > examples/trap_demo.hex

# multicore_demo (hart 1 を起動するので link_mp.ld でリンク。アトミック命令を使うので _a も必要)
riscv64-unknown-elf-gcc -march=rv32ima_zicsr -mabi=ilp32 -O2 -nostdlib -nostartfiles -I examples -T tools/link_mp.ld \
  tools/crt0.S examples/multicore_demo.c -o examples/multicore_demo.elf
riscv64-unknown-elf-objcopy -O binary examples/multicore_demo.elf examples/multicore_demo.bin
python tools/bin2hex.py examples/multicore_demo.bin > examples/multicore_demo.hex

# othello (2 ハートで探索。圧縮命令で ROM を節約。探索の再帰が深いので各ハートのスタックを 12 KB に。double の演算に -lgcc)
riscv64-unknown-elf-gcc -march=rv32imac_zicsr -mabi=ilp32 -O2 -nostdlib -nostartfiles -I examples -T tools/link_mp.ld \
  -Wl,--defsym=__hart_stack_size=0x3000 tools/crt0.S \
  examples/othello_embedded/main.c examples/othello_embedded/othello.c \
  examples/othello_embedded/evaluate.c examples/othello_embedded/search.c \
  examples/othello_embedded/rup.c -lgcc \
  -o examples/othello_embedded/othello.elf
riscv64-unknown-elf-objcopy -O binary examples/othello_embedded/othello.elf examples/othello_embedded/othello.bin
python tools/bin2hex.py examples/othello_embedded/othello.bin > examples/othello_embedded/othello.hex
# search_bench (sim/tb_othello_mp.v 用) は main.c を search_bench.c に替えて同様に
```

> `crt0.S` が `.data` の ROM→RAM コピーと `.bss` のゼロクリアを行うので、
> 初期値つきグローバル変数も通常どおり使えます。`link.ld` には ROM 32 KB /
> RAM 32 KB を超えたらリンクエラーになる `ASSERT` を入れてあります。

生成した `*.hex` はそのまま CPU の初期化ファイルとして使えます。
たとえば `fpga_top` の `INIT_FILE` を `examples/loop55.hex` または `examples/button_led.hex` に変更してください。

### 6. FPGA 実機の起動手順

1. 動かしたいサンプルを hex に変換します (上記「5. ビルドして使う」)。
  - 起動確認だけなら `examples/loop55.hex`
  - ボタン/LED の MMIO 確認なら `examples/button_led.hex`
  - UART まで一通り動かすなら `examples/printf_demo.hex`
  - 割り込みまで試すなら `examples/trap_demo.hex`
  - 2 ハートとアトミック命令を試すなら `examples/multicore_demo.hex`
2. `src/fpga_top.v` の `INIT_FILE` を使いたい hex に合わせます。
  - 既定値は `examples/loop55.hex` です。
  - `build.tcl` はここから hex のパスを読むので、変更箇所はこの1か所だけです。
3. 合成・配置配線します。

```powershell
& "C:\Gowin\<version>\IDE\bin\gw_sh.exe" build.tcl
```

4. Tang Primer 25K Dock の **USB-C** を PC に接続します (給電専用ポートではなく
   BL616 デバッガ側)。接続されると JTAG とシリアルポートが現れます。
5. 書き込みます。

```powershell
# 検出だけ確認する
powershell -ExecutionPolicy Bypass -File tools/program.ps1 -ScanOnly

# SRAM に書き込む (数秒。電源を切ると消える。まずはこちら)
powershell -ExecutionPolicy Bypass -File tools/program.ps1

# 外部SPIフラッシュに書き込む (電源を切っても残る)
powershell -ExecutionPolicy Bypass -File tools/program.ps1 -Flash
```

6. UART を使うサンプルなら、受信を確認します。

```powershell
# 8秒間受信する (ポートは1つだけなら自動検出)
powershell -ExecutionPolicy Bypass -File tools/uart_monitor.ps1

# 受信しつつ4秒後に 'Z' を送ってエコーを確認する
powershell -ExecutionPolicy Bypass -File tools/uart_monitor.ps1 -Seconds 10 -Send 'Z' -SendAfter 4

# 対話モード: 打った文字がそのままボードへ行く (Esc または Ctrl+] で終了)
powershell -ExecutionPolicy Bypass -File tools/uart_monitor.ps1 -Interactive

# 受信バイトを16進でも表示する (文字化けの切り分け用)
powershell -ExecutionPolicy Bypass -File tools/uart_monitor.ps1 -Interactive -ShowHex
```

> 起動メッセージは書き込み直後に流れてしまいます。取り逃したらリセット (S1) を
> 押しながら受信してください。

7. リセット (S1) 後の期待動作:
  - `loop55` : `led[0]` が約1.5Hzで点滅 (クロック生存)、`led[1]` が点灯
    (CPU が x1 = 55 を計算完了)
  - `button_led` : `user_btn` (S2) を押すたびに `led[1]` が反転
  - `printf_demo` / `uart_echo_c` : 115200bps のシリアル端末に出力
  - `trap_demo` : 例外の報告のあと、`led[1]` が 500ms ごとに反転して `tick N` を出力。
    送った文字は `rx 'X'` として返る
  - `multicore_demo` : 各項目の `ok` のあと `ALL OK` を出力 (2 ハート構成が必要。
    `fpga_top` は既定で 2 ハート)

> `tools/program.ps1` はビットストリームより新しい `src/*.v` があると警告します。
> 合成し直さずに古いビットストリームを焼く事故を防ぐためです。
>
> SRAM への書き込みは verify 無し (`--run 2`) を使っています。GW5A-25A で
> `--run 4` (SRAM Program and Verify) を試すと、書き込み自体は通るのに読み戻しで
> `Error: Verify failed of at 0` になります。この系列は SRAM のリードバックが
> 既定で無効なためで、verify の失敗は書き込み失敗を意味しません (実機で `--run 2`
> なら正常に動作することを確認済み)。
>
> `programmer_cli.exe` は Python を同梱しており `PYTHONIOENCODING` を継承します。
> `utf-8:surrogateescape` などが設定された環境では同梱 Python が起動時に落ちる
> (`Fatal Python error: Py_Initialize`) ため、スクリプトは子プロセスの間だけ
> Python 系の環境変数を外して呼び出します。手で `programmer_cli` を叩いて同じ
> エラーが出たときは、これらの変数を外してください。

### 7. 追加で便利な確認コマンド

```powershell
riscv64-unknown-elf-objdump -d examples/loop55.elf
```

## ツール

- **Gowin EDA** - 論理合成・配置配線
- **Icarus Verilog** - シミュレーション
- **GTKWave** - 波形表示
