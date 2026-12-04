# Mokz for Fcitx5 (x86_64)

高速Viterbi探索・MARISA-trie辞書・ニューラルリランカーを搭載した Fcitx5 用日本語入力アドオンです。

## 対応環境
- アーキテクチャ: x86_64 (AVX2 / AVX-512 ランタイム自動最適化・非対応CPU自動フォールバック)
- 公式サポート: Wayland 環境 (KDE Plasma 6 / GNOME / Hyprland 等)
- ベストエフォート: X11 環境 (Linux Mint / Xfce / i3wm 等 ※事前に im-config 等で Fcitx5 の有効化が必要)
- 対応ディストロ: Debian / Ubuntu 系、Fedora / RHEL 系、Arch Linux 系

## インストール方法

    tar -xzf fcitx5-mokz-v1.1.1-x86_64.tar.gz
    cd fcitx5-mokz-v1.1.1-x86_64
    sudo ./install.sh
    fcitx5 -r -d

再起動後、Fcitx5 設定 (fcitx5-configtool) を開き、入力メソッド一覧から「Mokz」を追加してください。

## 主な操作仕様
- Space / Tab: 変換候補の展開・選択移動
- Enter: 確定
- Shift + 英字: 直前の未確定日本語を保持したまま一時英語入力モードへ切替（確定時に自動で日本語入力へ復帰）
- 変換中の BackSpace: 表示中の変換テキストの末尾1文字を削除して即確定

## アンインストール方法

    sudo ./uninstall.sh
    fcitx5 -r -d

※ユーザー学習データは ~/.local/share/fcitx5/mokz に保持されます。不要な場合は手動で削除してください。

## 反映方法の注意（Wayland / X11）
- **Wayland 環境（KDE Plasma 6 / GNOME 等）**: `fcitx5 -r -d` を手動実行するとコンポジタとの接続が切れる場合があります。インストール後は **ログアウト → 再ログイン**（またはシステム設定の仮想キーボード再適用）で反映してください。
- **X11 環境**: `fcitx5 -r -d` で再起動して反映できます。
