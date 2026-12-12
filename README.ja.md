# GakuBurstBridge

[简体中文](README.md) | [English](README.en.md) | **日本語**

[インストール・アンインストールガイド](docs/INSTALLATION.ja.md) · [トラブルシューティング](docs/TROUBLESHOOTING.ja.md) · [バージョン互換性について](docs/COMPATIBILITY.ja.md)

## 概要

GakuBurstBridge は、[GakuMotion](https://github.com/crested-ezios/GakuMotion) 向けのオプションの Windows x64 ネイティブ物理コンパニオンライブラリです。モーション再生時にキャプチャしたキャラクターのボディ姿勢を、確認済みの Unity Burst Swing アニメーションストリームへ渡し、ゲーム公式の髪・スカート物理演算にモーション入力を読み取らせます。

現在、GakuMotion は既定でネイティブ物理を優先的に試行し、本コンパニオンライブラリが存在しないか未準備の場合は内蔵スプリング物理を使用します。ユーザー側で明示的に内蔵バックエンドを選択することも可能であり、通常のモーション・表情・カメラ再生に Bridge の導入は必須ではありません。

## 動作要件とファイル配置

### 前提条件
- [GakuLoader](https://github.com/crested-ezios/GakuLoader) プラグインローダーが導入済みであること（ゲームルート直下の `version.dll`）。
- [GakuMotion](https://github.com/crested-ezios/GakuMotion) モーション再生プラグインが導入済みであること（`GakuLoader/plugins/GakuMotion.dll`）。
- 対応バージョンの `GakuBurstBridge.dll`。

### ファイル配置パス

ゲームを終了した状態で、`GakuBurstBridge.dll` を以下の指定ディレクトリに配置してください：

```text
<ゲームルート>/
├── gakumas.exe
├── version.dll                              # GakuLoader コア
└── GakuLoader/
    └── plugins/
        ├── GakuMotion.dll                   # モーション再生プラグイン
        ├── GakuMotion.VmdImporter.Native.dll # VMD インポーター
        └── GakuBurstBridge.dll              # オンデマンドで読み込まれる物理コンパニオンライブラリ
```

## 使用方法とショートカットキー

配置完了後、ゲーム内で以下の手順により有効化します：

1. ゲームを起動して「アイドル撮影」に入ります。
2. **Ctrl+M** を押して GakuMotion コントロールパネルを呼び出します。
3. 「設定」タブへ切り替え、「物理エンジン」から「ネイティブ物理（既定・実験的）」を選択します。

## よくある質問とトラブルシューティング

1. **設定でネイティブ物理を選んでも有効にならない場合**：
   - 対応する DLL が `GakuLoader/plugins/GakuBurstBridge.dll` に配置されているか確認してください。
   - `GakuLoader/Logs/gakuloader.log` を開き、`BurstBridge` で検索して読込ログと初期化状態を確認してください。
2. **キャラクターの髪や衣装が異常に伸びる／振動する場合**：
   - モーションの移動量が過大な場合やフレームレートが急激に変動した場合、公式物理ソルバーが一時的な振動を起こすことがあります。
   - GakuMotion の設定からいつでもセカンダリ物理バックエンドを「内蔵物理」へ戻せます。
3. **完全にアンインストールする方法**：
   - ゲームを完全に終了したうえで、`GakuLoader/plugins/GakuBurstBridge.dll` を削除・移動してください。ネイティブバックエンドが利用不可になると内蔵物理へフォールバックし、もともと物理をオフにしていた場合はオフのまま維持されます。実行中のホットアンロードには非対応です。
4. **さらに詳しいトラブルシューティング**：
   - 詳細な診断方法と切り分け手順は [トラブルシューティングガイド](docs/TROUBLESHOOTING.ja.md) を参照してください。

## ソースからのビルド

### ビルド環境
- OS：Windows 10 / 11 64ビット
- コンパイラ：Visual Studio 2022（またはそれ以降、MSVC C++20 および Windows 10/11 SDK を含む）
- リリース用ソーススナップショットには必要な MinHook ソースが同梱されています。開発チェックアウトでサブモジュール構成になっている場合は、リポジトリ構成に従って初期化し依存関係が揃っていることを確認してください。

### ビルドコマンド
`GakuBurstBridge` のルートディレクトリで PowerShell を実行します：

```powershell
# Release ビルド（成果物は build/GakuBurstBridge.dll に出力）
powershell -NoProfile -File build.ps1

# ビルドおよび全5種の合成テストスイートを実行（ABI、Core、Quartz、Sleeve、Multi-Context テストを網羅）
$bridgeTestTemp = Join-Path (Get-Location) ('build/test-temp-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $bridgeTestTemp -Force | Out-Null
$env:TEMP = $bridgeTestTemp
$env:TMP = $bridgeTestTemp
powershell -NoProfile -File build.ps1 -RunTests
```

ビルド完了後、`build/GakuBurstBridge.dll` を手動でゲームディレクトリの `GakuLoader/plugins/` フォルダにコピーしてください。

### 開発者ドキュメント

> 本リポジトリの開発者ドキュメント、インターフェースコントラクト、およびバージョン適応 SOP の一部は AI Coding Agent によって作成されており、開発者が全項目を手動査読済みであることや、すべての調査過程を独立して再現可能であることを保証するものではありません。
> これらのドキュメントは主に開発過程における技術的知見、メンテナンス手順、検証根拠を保全することを目的としています。GakuBurstBridge は低レイヤーの実装詳細を多く含むため、今後の保守はソースコード、テスト記録、および AI Coding Agent を併用して進めることを推奨します。
> 開発過程の分析・実装・検証では主に Codex および ChatGPT を補助として利用しています。ドキュメント内の技術的結論には誤りや古い情報が含まれる可能性があります。

- [ドキュメント一覧ナビゲーション](docs/README.ja.md)
- [C ABI v2/v3 インターフェース定義](include/GakuBurstBridge.h) および [統合コントラクト](docs/INTEGRATION.md)
- [クライアント更新メンテナンスガイド](docs/MAINTENANCE_SOP.md)
- [開発者向けビルドと初回連携](docs/DEVELOPMENT.md)
- ソースコードは [MIT ライセンス](LICENSE) に準拠します。サードパーティ通知は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)、サードパーティ依存ライブラリのライセンス・声明は同通知および `deps/minhook/LICENSE.txt` を参照してください。
