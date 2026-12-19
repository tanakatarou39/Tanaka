# dolphin-gallium

Dolphin に、OpenGL や Vulkan を通さず Mesa の Gallium3D を直接使う描画バックエンドを作る試み。

- 要件の原本: [docs/REQUIREMENTS.md](docs/REQUIREMENTS.md)
- 設計と方針: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- 今どこまでできたか: [docs/STATUS.md](docs/STATUS.md)
- 実機検証の決まりと依頼: [validation/README.md](validation/README.md), [validation/request.md](validation/request.md)

## 中身

| 場所 | 中身 |
|---|---|
| `include/emugallium.h` | Dolphin などのエミュレーターから使う C の API |
| `mesa-overlay/` | Mesa に差し込むフロントエンドとターゲット（`libemugallium.so`） |
| `scripts/` | Mesa の取得・ビルド・テスト・環境記録・画像比較 |
| `tests/triangle/` | Gallium 単体で三角形を描くテスト |
| `validation/` | 実機検証の依頼・結果・ログ |

## すぐ試す（Linux）

```bash
scripts/fetch_mesa.sh ~/src/mesa-25.2.8
scripts/build_emugallium.sh ~/src/mesa-25.2.8 ~/build/emug-mesa llvmpipe,softpipe,radeonsi
scripts/build_tests.sh ~/build/emug-mesa build-tests
scripts/run_triangle.sh build-tests hw llvmpipe softpipe
```

必要なパッケージは `validation/request.md` の手順0にある。
