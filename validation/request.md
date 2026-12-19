# 検証依頼

## 検証#2b: iris で Dolphin の画面が真っ黒になる原因を絞る

検証#2 の途中報告で、iris では Gallium バックエンドのダンプ画面が全面黒だった（llvmpipe では一致）。
次の 3 つで、どこで黒になるかを絞る。どれも読むだけの調査で、システムは変えない。

### 1. コードを最新にしてビルドし直す
```bash
cd ~/dolphin-gallium-gh && git pull && git log --oneline -1
export RESULT_HOST=pc
scripts/build_emugallium.sh ~/src/mesa-25.2.8 ~/build/emug-mesa llvmpipe,softpipe,iris
scripts/build_tests.sh ~/build/emug-mesa build-tests
scripts/build_dolphin.sh ~/src/dolphin ~/build/dolphin ~/build/emug-mesa
```
（この版で、llvmpipe / softpipe で範囲指定のクリアが全面に効いていた不具合も直っている）

### 2. 単体テスト（Dolphin なし）
```bash
build-tests/roundtrip --driver hw --shaders build-tests
build-tests/roundtrip --driver llvmpipe --shaders build-tests
EMUG_TRACE=40 build-tests/roundtrip --driver hw --shaders build-tests 2>&1 | head -60
```
4 項目（クリア、転送、描画先テクスチャの読み込み、転送したテクスチャの読み込み）の PASS/FAIL を見る。

### 3. Dolphin のコマンド記録
```bash
python3 tests/dff/make_gx_triangle.py /tmp/gx_triangle.dff
u=$(mktemp -d); mkdir -p $u/Config
printf '[Movie]\nDumpFrames = True\nDumpFramesSilent = True\n' > $u/Config/Dolphin.ini
printf '[Settings]\nDumpFramesAsImages = True\n' > $u/Config/GFX.ini
EMUG_TRACE=400 EMUG_DRIVER=hw USER_DIR=$u scripts/run_dolphin.sh \
  ~/build/dolphin/Binaries/dolphin-emu-nogui /tmp/gx_triangle.dff 6 Gallium 2>&1 | grep -a '^emug:' > /tmp/pc_trace.txt
head -80 /tmp/pc_trace.txt
grep -a 'download' /tmp/pc_trace.txt | head -10
```
クラウドの llvmpipe での同じ記録が `validation/results/reference/gx_triangle_llvmpipe_trace.txt` にある。
`download ... first texel` の値が 1a1a1aff（背景の灰色）か 00000000 かが手がかりになる。

### 返してほしいこと（文字で）
- 手順 2 の出力全部
- 手順 3 の `head -80` と `grep download` の出力
- ビルドで失敗したら、そのエラー部分

---

## 検証#2: Dolphin 本体を Gallium（iris）で動かし、Vulkan（ANV）・OpenGL と比べる

**見たいこと:**
1. Dolphin の Gallium バックエンドが iris で動き、合成 FIFO ログの画面が Vulkan バックエンドと一致するか
2. 描画呼び出しが多い合成 FIFO ログで、1 フレームあたりの CPU 時間がバックエンドごとにどう違うか
   （Gallium 直結 / Vulkan on ANV / OpenGL on iris / OpenGL on zink）

**比べ方の前提:** 4 つとも **Intel の内蔵 GPU** で動かす。NVIDIA 側は参考として最後に 1 回だけ。
速度制限は切り、フレームの画像保存もしない（`scripts/bench_dff.sh` がそうする）。

### 0. 決まり（いつもと同じ）
ソースは直さない。インストールと sudo はオーナーに聞いてから。このリポジトリは公開なので、報告にホスト名・ユーザー名・個人のパスを書かない。
検証#1 で Mesa に入れた手直し（clc_helpers.cpp の 2 か所）は、今回も同じものが要るはずなので、
**入れた場合はその差分を `git diff` のまま報告に貼る**（こちらでスクリプトに取り込むため）。

### 1. リポジトリを最新にする
コードは GitHub の公開リポジトリ tanakatarou39/Tanaka の **dolphin-gallium** ブランチにある
（https://github.com/tanakatarou39/Tanaka/tree/dolphin-gallium）。公開なので認証は要らない。
```bash
git clone --single-branch -b dolphin-gallium https://github.com/tanakatarou39/Tanaka.git ~/dolphin-gallium-gh
cd ~/dolphin-gallium-gh && git log --oneline -1
export RESULT_HOST=pc   # 結果フォルダーにホスト名を使わない
```
検証#1 でバンドルから作った ~/dolphin-gallium は、そのまま残してよい（履歴が別なので pull はしない）。
以降の手順はすべて ~/dolphin-gallium-gh の中で行う。

### 2. libemugallium を iris 入りでビルド（検証#1 と同じ Mesa ツリーでよい）
```bash
scripts/build_emugallium.sh ~/src/mesa-25.2.8 ~/build/emug-mesa llvmpipe,softpipe,iris
```

### 3. Dolphin を取ってビルド（初回は数十分。Qt は使わない）
```bash
scripts/build_dolphin.sh ~/src/dolphin ~/build/dolphin ~/build/emug-mesa
```
Dolphin のビルドに足りないパッケージが出たら、一覧にしてオーナーに聞く。

### 4. 画面の一致を確認
```bash
python3 tests/dff/make_gx_triangle.py /tmp/gx_triangle.dff
python3 tests/dff/make_gx_triangle.py /tmp/gx_draws100.dff --draws 100 --pipelines 4
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.json EMUG_DRIVER=hw \
  scripts/compare_backends_dff.sh ~/build/dolphin/Binaries/dolphin-emu-nogui /tmp/gx_triangle.dff 8
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.json EMUG_DRIVER=hw \
  scripts/compare_backends_dff.sh ~/build/dolphin/Binaries/dolphin-emu-nogui /tmp/gx_draws100.dff 8
```
`VK_ICD_FILENAMES` は Vulkan を Intel に固定するため（ファイル名が違えば `ls /usr/share/vulkan/icd.d/` で確認）。
Gallium 側が iris を使ったかは、ログの `Gallium: device '...'` の行で分かる。

### 5. CPU 時間の比較
```bash
python3 tests/dff/make_gx_triangle.py /tmp/gx_draws2000.dff --draws 2000 --pipelines 4
B=~/build/dolphin/Binaries/dolphin-emu-nogui
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.json
EMUG_DRIVER=hw scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium Vulkan OGL
MESA_LOADER_DRIVER_OVERRIDE=zink scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 OGL   # OpenGL on zink
unset VK_ICD_FILENAMES; RUNS=1 scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Vulkan  # 参考: NVIDIA
```
OGL が headless で起動しない場合は、そのエラーを記録して飛ばしてよい。
同じ条件で 2 回目以降に数字が大きく変わるときは、CPU ガバナー（`collect_env.sh` に出る）も書く。

### 6. 返してほしいこと（文字で）
- `git log --oneline -1`、各手順が通ったか、失敗したらエラー部分（前後 50 行）
- 手順 4 の 2 つの `compare.json`
- 手順 5 の各 `summary.txt`（perf-summary の行）と、どの行がどのドライバーだったか
  （zink の行は「OGL on zink」、最後の行は「Vulkan on NVIDIA」と書き添える）
- Mesa に手直しを入れた場合はその `git diff`

---

## 検証#1: radeonsi で三角形を描けるか（Ryzen 7 PRO 4750G 内蔵GPU）

**見たいこと:** クラウドでは llvmpipe と softpipe でしか動かせていない。本物のGPU（Vega 8、radeonsi）で
1. `libemugallium.so` がビルドできるか（Ubuntu 26.04 の LLVM で Mesa 25.2.8 が通るか）
2. `--driver hw` で radeonsi が選ばれ、三角形が正しく描けるか（llvmpipe の画像と一致するか）
3. 1描画あたりの送信コスト（ログの `us/draw`）が llvmpipe と比べてどうか

**対象コミット:** このファイルを含むコミット（`git log -1` で確認して result.md に書く）

### 0. 事前確認（インストールはオーナーに聞いてから）

次が入っているか確認し、足りないものがあれば **一覧にしてオーナーに入れてよいか聞く**。勝手に入れない。

```
meson (1.4 以上) ninja-build ccache gcc g++ pkg-config python3-mako python3-yaml python3-pycparser
python3-packaging llvm-dev libclang-dev libdrm-dev libelf-dev bison flex glslang-tools zlib1g-dev
libexpat1-dev libzstd-dev
```

確認のしかた（入っていないものは `dpkg -s` が失敗する）:

```bash
for p in meson ninja-build ccache python3-mako python3-yaml python3-pycparser llvm-dev libdrm-dev \
         libelf-dev bison flex glslang-tools zlib1g-dev libexpat1-dev libzstd-dev; do
  dpkg -s "$p" >/dev/null 2>&1 && echo "ok   $p" || echo "MISSING $p"; done
meson --version; llvm-config --version; ls -l /dev/dri
```

`/dev/dri/renderD128` に今のユーザーが読み書きできること（`video` / `render` グループ）も確認する。

### 1. Mesa を取ってビルドする

```bash
cd <このリポジトリ>
scripts/fetch_mesa.sh ~/src/mesa-25.2.8
scripts/build_emugallium.sh ~/src/mesa-25.2.8 ~/build/emug-mesa llvmpipe,softpipe,radeonsi
```

- 初回は数分かかる。ビルド時間とステップ数は `validation/logs/` に自動で残る。
- **LLVM の版が合わずに meson setup が止まった場合:** エラー全文を残して止まり、オーナーに報告する。
  別の LLVM を入れる、などの対処は開発側が決める。

### 2. テストを作って走らせる

```bash
scripts/build_tests.sh ~/build/emug-mesa build-tests
scripts/run_triangle.sh build-tests hw llvmpipe softpipe
```

- `hw` が radeonsi を使ったかは `validation/results/<commit>/<host>/triangle/hw_thr0.json` の
  `driver` と `software`（0 ならGPU）で分かる。
- `compare.txt` に llvmpipe との画像比較が出る。

### 3. 落ちたとき・絵が違うときに追加で取るもの

```bash
# 例: hw で失敗したら、ログを増やしてもう一度
AMD_DEBUG=info EMUG_THREADED=0 build-tests/triangle --driver hw --shaders build-tests \
  --out /tmp/hw.ppm --json /tmp/hw.json > validation/logs/hw-amddebug-info.log 2>&1
AMD_DEBUG=useaco ...   # ACO の場合（Vega は既定で ACO のはず）
AMD_DEBUG=nir,vs,ps ... # シェーダーの中身（長いのでファイルへ）
```

これらは読むだけの調査で、システムは変えない。

### 4. 返してほしいもの（result.md に）

- コミット、`collect_env.sh` の出力の場所
- 手順1〜2の各コマンドが通ったか（通らなければエラーの要点と、ログの場所）
- `hw` / `llvmpipe` / `softpipe` × スレッドあり・なし の合否、`init_ms`、`first_frame_ms`、1描画あたりの送信時間（`submit_ms ÷ bench_draws`、ログの `us/draw`）
- 画像比較の結果（`compare.txt`）
- 気づいたこと（ただし直さない）
