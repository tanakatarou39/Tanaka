# 検証結果

## 検証#1 の結果（2026-12-19、PC セッションからチャンネル経由で受け取った要約）

ログ全文はまだこちらに届いていない。以下は PC セッションの報告をチャンネル側がまとめたもの。

- **GPU:** Intel i7-11800H の内蔵 GPU（UHD, TGL GT1）と NVIDIA RTX A3000。AMD GPU は無いので
  radeonsi は試せなかった。代わりに Intel の Gallium ドライバー **iris** で確認した。
- **ビルド:** Mesa 25.2.8 は LLVM 22.1.8 でビルド。LLVM 23 では apt の SPIRV-LLVM Translator 22.1 と
  ABI が合わず `mesa_clc` が落ちた。さらに Mesa の `clc_helpers.cpp` に 2 か所の手直し
  （UNUSED マクロの衝突回避、GetResourcesPath）が必要だった。iris は `mesa_clc` を使うため。
- **見つかった不具合:** `emug_device.c` のハードウェア探索で、採用した装置の枠を NULL にしたあと
  配列全体を `pipe_loader_release` していたため、iris の画面を作った直後に落ちていた。
  → 修正済み（コミット 6545119、共有フォルダー側では 5941554）。
- **三角形テスト:** llvmpipe / softpipe / iris すべて合格、基準画像と画素一致。
  - iris: 約 0.10 µs/draw（送信のみ）
  - llvmpipe: 約 0.45 µs/draw
- **zink:** `zink_compiler.c:2231 get_bo_var` で var=NULL の segfault。PC 側で調査中。
  こちらの見立て: emugallium は UBO を明示的なオフセット読み出しに下げたあと UBO 変数を消しているが、
  zink は UBO 変数が残っていることを前提にしている。zink 対応は優先度低（比較対象としては使う）。

## 検証#2 の結果（2026-12-19、コミット 16811dd、PC セッションの報告をチャンネル経由で受け取った要約）

- **ビルド:** Dolphin は 308 秒で通った。足りなかったパッケージは libxi-dev, libudev-dev, libevdev-dev（オーナーが入れた）。
- **画面:** Gallium は iris（'Mesa Intel(R) UHD Graphics (TGL GT1)'）で動いたが、ダンプ画面が全面黒
  （PSNR 12.19 dB、全画素が違う）。Vulkan（ANV、intel_icd.json）は正しい画面。
- **速度（gx_draws2000、thread_cpu_ms_per_frame を 3 回、wall はおおよその中央値）:**

| バックエンド / ドライバー | thread CPU ms/frame | wall ms/frame |
|---|---|---|
| Gallium / iris（※画面が黒なので参考外） | 3.29 / 3.36 / 3.36 | 3.4 |
| Vulkan / ANV | 3.67 / 3.95 / 3.81 | 5.5 |
| OpenGL / iris | 4.30 / 4.08 / 4.01 | 4.1 |
| OpenGL / zink | 4.44 / 8.29 / 4.88 | 4.9 |
| Vulkan / NVIDIA（参考、1 回） | 4.59 | 6.3 |

  Gallium の数字は描画が実際には何も書いていなかったので、比較には使えない。CPU ガバナーは powersave。
- **bench_dff.sh:** summary.txt が実行ごとに上書きされ最後の 1 行しか残らなかった → 追記式にして
  BENCH_LABEL を足した（2c3462b）。

## 検証#2b の結果（2026-12-19、コミット 530827e）

- **roundtrip（iris）:** 1 クリア PASS、2 転送 PASS、3 描画先テクスチャの読み込み FAIL（4096/4096 画素が
  クリア色のまま）、4 転送したテクスチャの読み込み FAIL（同じ）。llvmpipe は 4 つとも PASS。
- **Dolphin の記録（iris）:** 最初の読み戻しは llvmpipe と同じ値、2 回目以降は 00000000
  （llvmpipe は 1a1a1aff）。描画呼び出しは出ているのに何も書かれていない。
- **原因:** 頂点要素の並べ方。brw は VS が読む入力だけを場所順に詰めて読み、iris は頂点番号の要素を
  「要素数」番目に置く。こちらは場所ごとの穴埋め要素を作っていたため、頂点番号も属性もずれた所から
  読まれ、三角形がつぶれていた。2c3462b で st/mesa と同じく詰めて並べるよう直した。
