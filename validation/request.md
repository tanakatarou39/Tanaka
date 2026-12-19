# 検証依頼

## 検証U2: Adreno 830 で描画が空になる原因の切り分け（と U1 で止まった 2 件の修正確認）

U1 で止まった 2 件はスクリプト側で直した:
- **Android のリンク失敗:** OpenGL も Vulkan もない構成では Mesa main がコンパイラー（libnir）を空の版で作る。
  emugallium を入れたら本物を作るよう `mesa-patches/0002` を足した（`-Dopengl=true` は不要）。
  クラウドで Android と同じ設定のビルドが通り、softpipe で roundtrip が合格した。
- **PC の LLVM と SPIR-V 変換器の版:** `LLVM_CONFIG=<llvm-config>` で使う LLVM を選べるようにした
  （native file を手で書かなくてよい）。

Adreno 830 では clear と転送は通り、描画だけが何も出ない（エラーも crash もない）。原因が
(a) こちらの SPIR-V → NIR の作り方、(b) この版の freedreno の a8xx 描画、のどちらかを切り分ける:
- `EMUG_BUILTIN_SHADERS=1` で、SPIR-V を使わず Mesa 内蔵の単純なシェーダー（TGSI）で三角形を描く。
  これで出れば (a)、出なければ (b)。クラウドの llvmpipe / softpipe では内蔵シェーダーでも triangle が合格する。
- 参考プロジェクトの Mesa（830 で動いている版）に同じ overlay を載せてビルドし、830 で同じテストをする。
  これで出れば、こちらの版の Mesa に足りない修正がある。

**作業場所** は `$GW`、端末は決まりに従ってロックを取る（依頼メッセージで伝える）。
ソースは直さない。PC にも端末にも何も入れず、設定も変えない。参考プロジェクトのリポジトリにも書き込まない（読むだけ、
ソースが要るときは `$GW` の下に書き出す）。報告にホスト名・ユーザー名・個人のパス・端末のシリアル番号を書かない。

### 1. 最新にして Android 向けを作り直す（ビルドフォルダーは新しくする）
```bash
cd $GW/dolphin-gallium-gh && git pull && git log --oneline -1
export ANDROID_NDK_HOME=<前回と同じ NDK>
scripts/fetch_mesa.sh $GW/src/mesa-main
scripts/build_emugallium_android.sh $GW/src/mesa-main $GW/build/emug-android27b
scripts/build_tests_android.sh $GW/build/emug-android27b $GW/build/emug-android27b-tests
```
（PC 版は今回は作り直さなくてよい。作り直すときは `LLVM_CONFIG=<LLVM 22 の llvm-config>` を付ける。）

### 2. Adreno 830 の端末で切り分け
```bash
T=$GW/build/emug-android27b-tests
export ANDROID_SERIAL=<830 の端末>
DRIVERS=kgsl scripts/android_run_tests.sh $T                       # 前回と同じ結果になるはず
cp $T/tri_kgsl.ppm $GW/logs/u2_830_spirv.ppm 2>/dev/null || true
DRIVERS=kgsl TESTS=triangle DEVICE_ENV="EMUG_BUILTIN_SHADERS=1" scripts/android_run_tests.sh $T
cp $T/tri_kgsl.ppm $GW/logs/u2_830_builtin.ppm 2>/dev/null || true
DRIVERS=kgsl TESTS=triangle DEVICE_ENV="IR3_SHADER_DEBUG=disasm" scripts/android_run_tests.sh $T > $GW/logs/u2_830_disasm.txt 2>&1
```
同じ `IR3_SHADER_DEBUG=disasm` の triangle を Adreno 650 の端末でも 1 回（`$GW/logs/u2_650_disasm.txt`）。

### 3. 参考プロジェクトの Mesa で同じテスト（830 の端末）
参考プロジェクトの Mesa のうち、配備済み APK と同じコミット（無ければ今の作業ツリーの HEAD）を
`git archive` で `$GW/src/mesa-ref` に書き出す（参考プロジェクトのリポジトリは変えない）。
```bash
mkdir -p $GW/src/mesa-ref && git -C <参考プロジェクトの Mesa> archive <コミット> | tar -x -C $GW/src/mesa-ref
EMUG_SKIP_PATCHES=1 EXTRA_MESON_ARGS="-Dopengl=true" \
  scripts/build_emugallium_android.sh $GW/src/mesa-ref $GW/build/emug-android-ref
scripts/build_tests_android.sh $GW/build/emug-android-ref $GW/build/emug-android-ref-tests
ANDROID_SERIAL=<830 の端末> DRIVERS=kgsl scripts/android_run_tests.sh $GW/build/emug-android-ref-tests
```
`-Dopengl=true` は、そちらの Mesa にはこちらの 0002 が当たっていないため。ビルドが止まったら、その出力を報告する。

### 4. 返してほしいこと（文字で）
- `git log --oneline -1`、使った参考プロジェクトの Mesa のコミット
- 手順 2 の 3 回の出力（roundtrip・triangle、`MESA: error:` の行、crash reports）。内蔵シェーダーで三角形が出たかどうか
- `u2_830_disasm.txt` と `u2_650_disasm.txt` の、頂点シェーダーと画素シェーダーの逆アセンブル部分（各 120 行まで）
- 手順 3 の出力（830 で triangle が出たかどうか、roundtrip の結果）
- 参考プロジェクトの Mesa について（読むだけ）: 基点（26.2.5）から配備済み APK のコミットまでで、
  `src/gallium/drivers/freedreno/` と `src/freedreno/ir3/` を変えたコミットのうち、題名に
  a8xx / A8XX / 830 / gen8 を含むものの題名の一覧（30 件まで）

---

## 検証U1: 上流追従に切り替えたあとの最初の確認（PC と Android）

Mesa を 25.2.8 から上流 main（27.0.0-devel、KGSL と Adreno 8xx の対応を載せた公開フォーク）に、
Dolphin を 2026-12-19 の master に上げた（`scripts/mesa_pin.env`、手順は `docs/UPSTREAM.md`）。
クラウドでは llvmpipe / softpipe で roundtrip・triangle が合格し、Dolphin の 4 つの比較が Vulkan と画素一致した。
今回は PC（iris）と Android（Adreno 650 と 830）で同じことを確かめる。これまでの数字は前の版のものなので比べない。

**作業場所:** すべて `$GW`（依頼メッセージで伝える場所。PC の `$HOME` は使わない）の下で行う。
ソースは直さない。PC にも端末にも何も入れず、設定も変えない。
報告にホスト名・ユーザー名・個人のパス・端末のシリアル番号を書かない（パスは `$GW` に置き換える）。

**Dolphin のソースは新しく clone する**（`$GW/src/dolphin`）。`scripts/build_dolphin.sh` は自分で clone した
フォルダーにしか触らない作りにしたので、ほかの作業が入った Dolphin のリポジトリには何もしない。

### 0. 前提の確認（足りなければ、入れずにその旨を報告して止まる）
```bash
export GW=<作業場所>
meson --version                                   # 1.7 以上が要る（Mesa main の要求）
pkg-config --modversion LLVMSPIRVLib SPIRV-Tools   # iris のビルドに要る（前回 iris を作れた環境なら有るはず）
df -h $GW | tail -1                               # 空き容量（Mesa と Dolphin で数 GB）
```
meson が古いときは止まって報告する（入れるかどうかはオーナーが決める）。

### 1. 取得とビルド（PC）
```bash
cd $GW/dolphin-gallium-gh && git pull && git log --oneline -1
export RESULT_HOST=pc
scripts/fetch_mesa.sh $GW/src/mesa-main
scripts/build_emugallium.sh $GW/src/mesa-main $GW/build/emug-mesa27 llvmpipe,softpipe,iris
scripts/build_tests.sh $GW/build/emug-mesa27 $GW/build/tests27
scripts/build_dolphin.sh $GW/src/dolphin $GW/build/dolphin27 $GW/build/emug-mesa27
B=$GW/build/dolphin27/Binaries/dolphin-emu-nogui
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.json
mkdir -p $GW/dff
python3 tests/dff/make_gx_triangle.py $GW/dff/gx_triangle.dff
python3 tests/dff/make_gx_triangle.py $GW/dff/gx_draws100.dff --draws 100 --pipelines 4
python3 tests/dff/make_gx_triangle.py $GW/dff/gx_draws2000.dff --draws 2000 --pipelines 4
```
Mesa の取得はフォークの GitHub から、Dolphin は Dolphin の GitHub から（どちらもビルドフォルダーの中だけ）。

### 2. PC の画面一致と速さ
```bash
$GW/build/tests27/roundtrip --driver hw --shaders $GW/build/tests27
EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B $GW/dff/gx_triangle.dff 8
EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B $GW/dff/gx_draws100.dff 8
FRAME=60 EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B $GW/dff/gx_draws2000.dff 30
EMUG_DRIVER=hw scripts/bench_dff.sh $B $GW/dff/gx_draws2000.dff 12 Gallium Vulkan
EMUG_DRIVER=hw EMUG_THREADED=1 BENCH_LABEL=threaded scripts/bench_dff.sh $B $GW/dff/gx_draws2000.dff 12 Gallium
```

### 3. Android 向けビルドと端末
```bash
export ANDROID_NDK_HOME=<前回と同じ NDK>
scripts/build_emugallium_android.sh $GW/src/mesa-main $GW/build/emug-android27
scripts/build_tests_android.sh $GW/build/emug-android27 $GW/build/emug-android27-tests
```
端末は決まりに従ってロックを取り、`ANDROID_SERIAL=<端末>` で 1 台ずつ:
- Adreno 650 の端末（前回 kgsl が通ったもの）
- Adreno 830 の端末（今回の版で初めて対応する）
```bash
ANDROID_SERIAL=<端末> scripts/android_run_tests.sh $GW/build/emug-android27-tests
```
kgsl が失敗したら `FD_DEBUG=msgs` を付けてもう 1 回。

### 4. 返してほしいこと（文字で）
- `git log --oneline -1`、`$GW/src/mesa-main` と `$GW/src/dolphin` のコミット（`git -C ... log --oneline -1`）
- meson の版、ビルドが止まったらエラー部分（前後 50 行）
- PC: roundtrip の最後の行、3 つの `compare.json`、`summary.txt` 全体
- Android: 端末ごとに `gpu_model`、roundtrip と triangle の出力、`MESA: error:` の行、crash reports の行、
  `tri_kgsl.ppm` と `tri_softpipe.ppm` の比較（`python3 scripts/compare_images.py ... tri_softpipe.ppm ... tri_kgsl.ppm`）

---

## 検証A1（6 回目）: Adreno 6xx/7xx の端末で KGSL の描画を確かめる

5 回目で kgsl の segfault は解消し、softpipe も合格（Android 15 の端末で 1.95 µs/draw）。
ただしその端末の GPU は Adreno 830（a8xx 世代）で、固定している Mesa 25.2.8 には a8xx の定義も
描画の処理も一切ない（`unsupported GPU id`）。a8xx は新しい世代で、レジスターの定義、シェーダーの命令、
ドライバーの処理が増えるため、25.2.8 に部分的に足して動かすのは現実的でない。a8xx は Mesa の版を上げて対応する。
今回は、25.2.8 が対応している Adreno 6xx/7xx の端末で、KGSL 経由の描画そのものを確かめる。
コードの変更はなく、前回のビルドをそのまま使ってよい。

公開ブランチの最新（この依頼文が入ったコミット）。ソースは直さない。PC にも端末にも何も入れず、設定も変えない。
報告にホスト名・ユーザー名・個人のパス・端末のシリアル番号を書かない。

端末で行うのは、テスト用のプログラムを `/data/local/tmp/emug` に置いて実行することだけ。
終わると自動で消す（アプリのインストールや setprop はこの依頼ではしない）。
端末は、依頼メッセージで伝える決まりに従ってロックを取ってから使い、終わったら外す。
`adb` には使う端末を `ANDROID_SERIAL=<端末>` で指定する（スクリプトはそのまま渡す）。

### 0. 前提の確認（足りなければ、入れずにその旨を報告して止まる）
```bash
ls -d ~/Android/Sdk/ndk/* /opt/android-ndk* ~/android-ndk* 2>/dev/null   # 既にある NDK（参考プロジェクトで使っているもので良い）
adb devices -l | sed 's/^[^ ]* /<serial> /'                              # 端末がつながっているか
which glslangValidator
```
`ANDROID_NDK_HOME` には既にある NDK のフォルダーを指定する。

### 1. 最新にして Android 向けにビルド
`build_emugallium_android.sh` は、Mesa のソースにまだ当たっていないパッチ（0005）だけを当てる。
「patches applied out of order」や「does not apply」で止まったら、ソースは変わっていないのでその出力を報告する。
```bash
cd ~/dolphin-gallium-gh && git pull && git log --oneline -1
export ANDROID_NDK_HOME=<既にある NDK のフォルダー>
scripts/build_emugallium_android.sh ~/src/mesa-25.2.8 ~/build/emug-android
scripts/build_tests_android.sh ~/build/emug-android ~/build/emug-android-tests
file ~/build/emug-android-tests/libemugallium_dolphin.so
"$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf -n ~/build/emug-android-tests/libemugallium_dolphin.so | grep -i "build id"
```
初回は meson が Mesa 同梱の libdrm の wrap をダウンロードする（ビルドフォルダーの中だけ）。

### 2. 端末で実行
Adreno の端末のうち、GPU が 6xx か 7xx のものを使う（`cat /sys/class/kgsl/kgsl-3d0/gpu_model` で分かる。
スクリプトも表示する）。Adreno 830（8xx）と 506（5xx）の端末は今回は使わない。6xx/7xx の端末が
すべて別の作業で使われているときは、空くのを待つか、待てなければその旨を報告して止まる。
```bash
scripts/android_run_tests.sh ~/build/emug-android-tests
FD_DEBUG=msgs scripts/android_run_tests.sh ~/build/emug-android-tests     # kgsl が失敗したときだけ（freedreno の詳しいメッセージ）
FD_DEBUG=sysmem scripts/android_run_tests.sh ~/build/emug-android-tests   # kgsl は動いたが画像がおかしいときだけ
```

### 3. 返してほしいこと（文字で）
- `git log --oneline -1`、使った NDK の版（`source.properties` の Pkg.Revision）
- 端末の機種名・Android の版・`ro.hardware`、`/dev/kgsl-3d0` と `/dev/mali0` の `ls -l` の行（スクリプトが表示する）
- roundtrip と triangle の出力全部（kgsl / softpipe とも）
- `tri_kgsl.ppm` と `tri_softpipe.ppm` が両方取れたら、`python3 scripts/compare_images.py ~/build/emug-android-tests/tri_softpipe.ppm ~/build/emug-android-tests/tri_kgsl.ppm` の出力
- ビルドや実行が失敗したら、エラー部分（前後 50 行）
- `MESA: error:` で始まる行はすべて（どの段階で失敗したかが出る）
- `== crash reports since ...` の下に出た行すべて（backtrace の関数名が原因の手がかりになる）
- GPU の型番（スクリプトが表示する `gpu_model`）。kgsl で triangle が出たら `tri_kgsl.ppm` を PNG にして返してほしい

### 4. Mesa の版を上げる判断のために（参考プロジェクトのコードを読むだけ、変更しない）
参考プロジェクトの Mesa（26.2.5 基点）について、数行ずつで良い:
- Mesa のソースの場所の種類（取得した tarball / git の clone）と、正確な版（タグかコミット）
- `docs/patches.md` に載っているパッチの題名の一覧（中身は不要）
- `src/gallium/drivers/freedreno/freedreno_screen.c` の世代ごとの分岐（`switch (screen->gen)`）に 8 があるか、
  あればどの関数を呼ぶか（fd6 系か、別の a8xx 用か）
- `src/freedreno/drm/kgsl/` が Mesa 本体にあるものか、パッチで足したものか（パッチの一覧から分かる範囲で）
- `src/freedreno/drm/kgsl/kgsl_pipe.c` の `kgsl_pipe_get_param` が扱う param の一覧

### 5. 表示経路について教えてほしいこと（コードを読むだけ、変更しない）
表示経路の設計に使う。参考プロジェクトが端末の画面に出すとき:
- AHardwareBuffer（または ANativeWindow のバッファー）から dma-buf の fd をどうやって取り出しているか
  （`AHardwareBuffer_getNativeHandle` の `data[0]` を使うか、EGLImage 経由か、別の方法か）
- 取り出した fd を Gallium 側にどう渡しているか（`resource_from_handle` の WINSYS_HANDLE_TYPE_FD か、ほかか）、
  フォーマット・stride・modifier をどこから得ているか
- 描画の完了をどう待たせているか（sync fd / fence を使うか、glFinish 相当か）
該当するファイル名と関数名、数行の要約で良い（コードの貼り付けは不要）。

---

## 検証#2g: 定数のレコード化（定数を 1 回だけ結び、描画ごとは番号だけ）の効果

コミット cbab5b7。ソースは直さない。何も入れず、設定も変えない。報告にホスト名・ユーザー名・個人のパスを書かない。

### 1. 最新にしてビルド（Mesa 側と Dolphin 側の両方）
```bash
cd ~/dolphin-gallium-gh && git pull && git log --oneline -1
export RESULT_HOST=pc
scripts/build_emugallium.sh ~/src/mesa-25.2.8 ~/build/emug-mesa llvmpipe,softpipe,iris
scripts/build_tests.sh ~/build/emug-mesa build-tests
scripts/build_dolphin.sh ~/src/dolphin ~/build/dolphin ~/build/emug-mesa
B=~/build/dolphin/Binaries/dolphin-emu-nogui
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.json
```

### 2. 画面の一致（結果は条件ごとに別フォルダー）
```bash
build-tests/roundtrip --driver hw --shaders build-tests
EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_triangle.dff 8
EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_draws100.dff 8
FRAME=60 EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_draws2000.dff 30
EMUG_THREADED=1 FRAME=60 EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_draws2000.dff 30
```
Gallium のログに `uniform_index=true` が出ていることも確認する。

### 3. 速さ
```bash
EMUG_DRIVER=hw scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium Vulkan
EMUG_DRIVER=hw EMUG_UNIFORM_INDEX=0 BENCH_LABEL=ubo scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium
EMUG_DRIVER=hw EMUG_THREADED=1 BENCH_LABEL=threaded scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium
EMUG_DRIVER=hw scripts/profile_dff.sh $B /tmp/gx_draws2000.dff 8 Gallium
```

### 4. 返してほしいこと（文字で）
- `git log --oneline -1`、roundtrip の最後の行、4 つの `compare.json`
- `summary.txt` 全体と、`profile_gx_draws2000/Gallium.txt` の先頭 120 行（パスは ~ に置き換える）
- 失敗があればエラー部分（前後 50 行）

---

## 検証#2f: フェンスをやめたリングで、スレッド化の速さを測り直す

検証#2e では、リングの空きを知るためのフェンスがスレッド化を遅くしていた。コミット b2d0240 で、
使い切ったら新しいバッファに替える方式にした（フェンスなし）。ソースは直さない。何も入れず、設定も変えない。

### 1. 最新にしてビルド（Dolphin 側も変わったので作り直す）
```bash
cd ~/dolphin-gallium-gh && git pull && git log --oneline -1
export RESULT_HOST=pc
scripts/build_emugallium.sh ~/src/mesa-25.2.8 ~/build/emug-mesa llvmpipe,softpipe,iris
scripts/build_dolphin.sh ~/src/dolphin ~/build/dolphin ~/build/emug-mesa
B=~/build/dolphin/Binaries/dolphin-emu-nogui
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.json
```

### 2. 画面の一致
```bash
FRAME=60 EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_draws2000.dff 30
EMUG_THREADED=1 FRAME=60 EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_draws2000.dff 30
```

### 3. 速さ
```bash
EMUG_DRIVER=hw scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium Vulkan
EMUG_DRIVER=hw EMUG_THREADED=1 BENCH_LABEL=threaded scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium
```

### 4. 返してほしいこと（文字で）
- `git log --oneline -1`、2 つの `compare.json`、`summary.txt` 全体
- 失敗があればエラー部分（前後 50 行）

---

## 検証#2e: リングバッファ化の効果を iris で測る

コミット 47a533e で、頂点・インデックス・定数を常時マップしたリングバッファに直接書くようにした
（クラウドでは画面一致）。iris で、前の方式（EMUG_STREAMS=0）と比べる。
ソースは直さない。インストール、sudo、設定変更はしない。報告にホスト名・ユーザー名・個人のパスを書かない。

### 1. 最新にしてビルド（今回は Dolphin 側も変わったので作り直す）
```bash
cd ~/dolphin-gallium-gh && git pull && git log --oneline -1
export RESULT_HOST=pc
scripts/build_emugallium.sh ~/src/mesa-25.2.8 ~/build/emug-mesa llvmpipe,softpipe,iris
scripts/build_tests.sh ~/build/emug-mesa build-tests
scripts/build_dolphin.sh ~/src/dolphin ~/build/dolphin ~/build/emug-mesa
B=~/build/dolphin/Binaries/dolphin-emu-nogui
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.json
```

### 2. 画面の一致（最後のはリングが何周もした後の 60 フレーム目）
```bash
build-tests/roundtrip --driver hw --shaders build-tests
EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_triangle.dff 8
EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_draws100.dff 8
FRAME=60 EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_draws2000.dff 30
```

### 3. 速さ（同じ回で Vulkan も測り直す）
```bash
EMUG_DRIVER=hw scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium Vulkan
EMUG_DRIVER=hw EMUG_STREAMS=0 BENCH_LABEL=nostreams scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium
EMUG_DRIVER=hw EMUG_THREADED=1 BENCH_LABEL=threaded scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium
EMUG_DRIVER=hw scripts/profile_dff.sh $B /tmp/gx_draws2000.dff 8 Gallium
```

### 4. 返してほしいこと（文字で）
- `git log --oneline -1`
- 手順 2 の roundtrip の最後の行と 3 つの `compare.json`
- 手順 3 の `summary.txt` 全体と、`profile_gx_draws2000/Gallium.txt` の先頭 120 行（パスは ~ に置き換える）
- 失敗があればエラー部分（前後 50 行）

---

## 検証#2d: CPU 時間の「床」と内訳を測る（ソースは直さない、何も入れない）

検証#2c で、Gallium と Vulkan の CPU 時間はほぼ同じだった。どこを削れば大きく差がつくかを決めるため、
次の 3 つを測る。インストール、sudo、設定変更はしない。perf が無ければ手順 4 は飛ばす。

### 1. 最新にする（Mesa と Dolphin のビルドし直しは不要）
```bash
cd ~/dolphin-gallium-gh && git pull && git log --oneline -1
export RESULT_HOST=pc
B=~/build/dolphin/Binaries/dolphin-emu-nogui
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.json
```

### 2. 床: 描画しない Null バックエンド
```bash
scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Null
```
Dolphin の共通部分だけの CPU 時間。Gallium / Vulkan との差が、バックエンドとドライバーの取り分になる。

### 3. iris のスレッド化（Gallium の threaded context。ドライバーの仕事を別スレッドに移す）
```bash
EMUG_THREADED=1 EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_draws100.dff 8
EMUG_THREADED=1 EMUG_DRIVER=hw BENCH_LABEL=threaded scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium
```
Vulkan バックエンドは標準で提出用の別スレッドを持っているので、これで条件がそろう。

### 4. perf での内訳（`command -v perf` で見つかる場合だけ）
```bash
EMUG_DRIVER=hw scripts/profile_dff.sh $B /tmp/gx_draws2000.dff 8 Gallium
scripts/profile_dff.sh $B /tmp/gx_draws2000.dff 8 Vulkan
```
`perf_event_paranoid` の制限で動かなければ、エラーだけ書いて飛ばす（設定は変えない）。

### 5. 返してほしいこと（文字で）
- `git log --oneline -1`
- 手順 2・3 の `summary.txt` 全体と、手順 3 の `compare.json`
- 手順 4 が動いたら、2 つの `.txt` の先頭 120 行ずつ（パスはホーム以下を ~ に置き換える）
- 失敗があればエラー部分（前後 50 行）

---

## 検証#2c: 頂点要素の修正後に、iris での一致と速度をもう一度見る

検証#2b で、iris では描画が何も書いていないと分かった。原因は頂点要素の並べ方だった。
Intel のシェーダーコンパイラーは「シェーダーが実際に読む入力だけを、場所の順に詰めて」並んでいる前提で、
頂点番号（gl_VertexIndex）もその直後に置く。こちらは場所ごとに 1 つずつ穴埋めの要素を作っていたので、
iris では位置も頂点番号もずれた要素から読んでいた。llvmpipe は場所の番号を直接見るので問題が出なかった。
コミット 2c3462b で、読む入力だけを詰めて並べるようにした（クラウドの llvmpipe / softpipe では全テスト合格、
Dolphin の画面も Vulkan と一致のまま）。

ソースは直さない。インストール、sudo、CPU ガバナーなどの設定変更はオーナーに聞いてから。報告にホスト名・ユーザー名・個人のパスを書かない。

### 1. 最新にしてビルド（Dolphin は作り直さなくてよい。共有ライブラリーを読むだけなので）
```bash
cd ~/dolphin-gallium-gh && git pull && git log --oneline -1
export RESULT_HOST=pc
scripts/build_emugallium.sh ~/src/mesa-25.2.8 ~/build/emug-mesa llvmpipe,softpipe,iris
scripts/build_tests.sh ~/build/emug-mesa build-tests
```

### 2. 単体テスト（4 項目とも PASS になるはず）
```bash
build-tests/roundtrip --driver hw --shaders build-tests
```

### 3. 画面の一致
```bash
B=~/build/dolphin/Binaries/dolphin-emu-nogui
export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/intel_icd.json
EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_triangle.dff 8
EMUG_DRIVER=hw scripts/compare_backends_dff.sh $B /tmp/gx_draws100.dff 8
```

### 4. CPU 時間の比較（検証#2 の手順 5 と同じ。summary.txt は追記になり、BENCH_LABEL で区別できる）
```bash
cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor   # 記録だけ。変えない
EMUG_DRIVER=hw scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Gallium Vulkan OGL
MESA_LOADER_DRIVER_OVERRIDE=zink BENCH_LABEL=zink scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 OGL
unset VK_ICD_FILENAMES; RUNS=1 BENCH_LABEL=nvidia scripts/bench_dff.sh $B /tmp/gx_draws2000.dff 12 Vulkan
```

### 5. 返してほしいこと（文字で）
- `git log --oneline -1`
- 手順 2 の出力
- 手順 3 の 2 つの `compare.json`
- 手順 4 のガバナーと `summary.txt` 全体
- 失敗があればエラー部分（前後 50 行）

---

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
