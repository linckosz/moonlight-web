<div align="center">

<img src="frontend/assets/logo.png" alt="Moonlight‑Web logo" width="128" />

# Moonlight‑Web

[English](README.md) · **日本語**

**PC ゲームを、どのブラウザーからでもストリーミング。**\
ゲーミング PC にインストールするだけ — そのマシン**自身**で画面をキャプチャしてエンコードするので、別のストリーミングサーバーは不要です。\
プレイする側にも何もインストールしません: URL を開くだけ。LAN からでも、どこからでも。\
LAN の Wi‑Fi で画面から画面まで **20 ms** 未満、インターネット経由で約 **25 ms**。

**🌐 Web サイト: [moonlightweb.top](https://moonlightweb.top/ja/)** — スクリーンショット、[インストールガイド](https://moonlightweb.top/ja/guides/windows.html)、[よくある質問](https://moonlightweb.top/ja/faq.html)\
**💬 コミュニティ: [Discord](https://discord.gg/wfbesPx4UB)** — 質問、サポート、新リリースのお知らせ

[![Discord](https://img.shields.io/badge/Discord-join%20the%20chat-5865F2?logo=discord&logoColor=white)](https://discord.gg/wfbesPx4UB)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
![Qt](https://img.shields.io/badge/Qt-6.11-41CD52?logo=qt&logoColor=white)
![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![WebRTC](https://img.shields.io/badge/Transport-WebRTC-333?logo=webrtc)
![Platforms](https://img.shields.io/badge/Server-Windows%20%C2%B7%20Linux%20%C2%B7%20macOS-success)

</div>

> [!NOTE]
> この日本語版は英語の [`README.md`](README.md) の翻訳です。内容が食い違う場合は英語版が正です。

---

<a id="what-it-does"></a>
## できること

Moonlight‑Web はゲーミング PC をストリーミングの配信元にし、**最新のブラウザーがあるあらゆるデバイス**（PC、Mac、タブレット、スマートフォン、テレビ）をクライアントにします。インストールが必要なのはサーバーだけです。

*Moonlight‑Web（[moonlightweb.top](https://moonlightweb.top/ja/)）と [moonlight-web-stream](https://github.com/MrCreativ3001/moonlight-web-stream) は、名前は似ていますが別のプロジェクトです: moonlight-web-stream は Sunshine ホスト用の Web クライアント、Moonlight‑Web はインストールした PC 自身をストリーミングし、Sunshine とのペアリングもできます。*

- 🖥️ **独自のキャプチャ・エンコードエンジン** — 動かしたマシンがそのままホストになります: Sunshine もペアリングも PIN も不要。ディスプレイごとに 1 枚のカード。Windows、Linux、macOS。
- 🎮 **低遅延ストリーミング** 最大 4K HDR、240 FPS、**H.264 / HEVC / AV1**、**NVENC · AMF · Quick Sync · VA‑API · VideoToolbox** に対応（ソフトウェアへのフォールバックあり）。
- 🌐 **WebRTC 転送**（DataChannel + RTP メディアトラック）、直接接続、UDP 優先で TCP へ自動フォールバック。ホストの直接アドレスでは WSS。
- 🔊 **Opus 音声**、適応型ジッターバッファ、ステレオ。
- 🎙️ **自分のマイクをホストで使う**（任意、設定 → *マイクを送る*）: あなたの声がホストのゲームやチャットアプリにマイクとして届き、ストリーム中にミュートボタンもあります。Linux では「MoonlightWeb Microphone」、Windows では VB‑CABLE などの仮想ケーブルを使います。MoonlightWeb が動いている PC が対象です（[詳細](docs/wiki/05-Streaming-and-Transports.md#54-audio-path)）。選ぶまではオフ。ホスト側で視聴者のマイクを拒否することもできます（管理ページ、または `--allow-viewer-microphone off`）。
- ⌨️🖱️🎮 **すべての入力**: キーボード、マウス（ポインターロック）、タッチトラックパッド、振動対応の **Xbox/PS ゲームパッド**、タッチ画面では**画面上のコントローラー**。Wolf や Apollo のホストでは、**ペンが筆圧と傾きつきで描けます**。Sunshine も同じペンのメッセージを受け取りますが、まだ試していません。スマートフォンのキーボードは、Windows ホストのあらゆるウィンドウ（古いコンソールも含む）に入力できます。Windows ではロック画面や UAC の確認画面にも届き、タッチキーボードのバーから **Ctrl+Alt+Del** も使えます（Ctrl、Alt、Del の順）。Win キーは Shift、Ctrl、Alt と同じようにロックされるので、Win+L や Win+R もできます。マウスがつながっていない Windows PC でもポインターがストリームに映り、ゲームはマウスを認識します。キーボードがなくても、ゲーミングモードではキーボードとして認識されます。**ハンドルコントローラー、フライトスティック、ラジコン用プロポ**も、Xbox パッドとして、またはデバイスそのままとしてゲームに送れます。フォースフィードバックにも対応（[下記参照](#controllers)）。
- 🤝 **他のホストともペアリング** — Sunshine/Apollo、Wolf、MultiSeat: [下記参照](#other-hosts-it-can-pair-with)。mDNS での検出、PIN でのペアリング、複数ホスト。
- 🌍 **インターネットアクセス**（任意）: `stream.moonlightweb.top/「id」` のアドレスで、あなたの名前で何かが公開されることはありません。
- 🪄 **映像補正**（おまけ）: ブラウザーで GPU によるアップスケーリングとシャープ化。
- 👥 **セッション共有**: 最大 3 人を、視聴者、ゲームパッドのプレイヤー、フルコントロールとして招待。

<div align="center">

![ホーム — ホストの一覧](docs/screenshots/ja/home.png)

| 🖥️ デスクトップ | 📱 モバイル |
|:---:|:---:|
| ![ブラウザーでのデスクトップのストリーミング](docs/screenshots/ja/desktop.png) | ![仮想キーボードを使った iPhone でのストリーミング](docs/screenshots/ja/mobile.png) |

</div>

---

<a id="how-it-works"></a>
## 仕組み

1. **ゲーミング PC にサーバーをインストール。**
2. **ブラウザーを開く**: `https://localhost`、PC の LAN の IP アドレス、外からなら[入口リンク](#internet-access)。
3. **その PC はもう一覧にあります**: `<ホスト名> — MoonlightWeb Host` として、ディスプレイごとに 1 枚のカード。ペアリングは不要です。
4. **ディスプレイをクリックしてストリーミング。** LAN 上の他のホストも横に表示され、[ペアリング](#other-hosts-it-can-pair-with)できます。

**ネイティブエンジン**は、キャプチャした GPU のサーフェスを、WebRTC 接続を持つ同じプロセス内で GPU エンコーダーに直接渡します: `capture → encode (zero‑copy) → SCTP/DTLS → browser`。ループバック、RTSP、RTP、FEC は通りません。RTX 5060 Ti・1440p で、フレームの取得に **0.06 ms**、エンコードに **3.46 ms**、メモリコピーは **1 回**。\
ブラウザーは **WebCodecs + WebGPU/canvas** でデコードし、音声はブラウザー自身の **WebRTC** プレーヤーで再生します（WSS へのフォールバック時は **AudioWorklet**）。

**Intel GPU では、映像は D3D12 のチェーンを通ります**: 変換とエンコードはゲームに遅れないキューで行われ、独自のレート制御を持ちます。ゲーム中の Arc A380 では、ホスト側の時間が半分になりました。NVIDIA と AMD は、そちらで速かった D3D11 の経路のままです。**Linux の AMD GPU では**、ドライバーが実際の映像で正しくエンコードできると確認できた時点で、HEVC と AV1 は最初から最後まで Vulkan Video を通ります: ほとんど動かないデスクトップなら 1 Mbit/s 未満で済みます（Mesa 26 の VA-API ではほぼ最大ビットレートのままでした）。H.264 を担う VA-API にも画質の下限が付き、静止したデスクトップでビットレートを使い切ることはなくなりました。それ以外の場合と H.264 では、変換は VA-API の手前の Vulkan で行われます: iGPU を使い切るゲーム中でも、画面からエンコード済みの映像まで 8 ms（GL 経由では Mesa のバージョンにより 15〜38 ms）。何か失敗しても、ストリームを切らずに古い経路に戻ります。**管理 → 詳細 → 映像パイプライン**でチェーンを手動で選べます（`native_video_pipeline`: `auto`、`d3d11`、`d3d12`。Linux では `auto`、`vaapi`、`vulkan`）。

**PyroWave（有線 LAN 専用）** がコーデックの選択肢に加わります。Ethernet につながったデバイスから Windows のネイティブホストをストリーミングする場合に使えます: 毎フレームがまるごと送られ（120 fps で約 130 Mbit/s）、ページが GPU でデコードします — WebGPU、または WebGPU が使えない環境（Linux の Chrome、Safari 18）では WebGL2。どちらも参照デコーダーと照合済みです。NVIDIA の PC では HEVC より約 1 ms 早く映像が届きますが、文字のシャープさは劣り、HDR は使えません。対応するホストがない場合、この項目は理由つきでグレー表示になり、実行できない選択は「自動」としてストリーミングされます。

**GPU が複数ある PC では、ディスプレイごとにエンコードする GPU を選べます。** Windows では、ディスプレイのカードにそれをエンコードできる GPU が並び、先頭は **自動**（そのディスプレイ自身の GPU）です。選ぶのはホストの管理者で、そのディスプレイの次のストリームから反映され、実行中のストリームはエンコーダーを変えません。他の人には、どの GPU かが表示されるだけです。

> エンジンは Windows のサービスの下でも、ログオン中のユーザーのセッションで動きます。動かせない場合（使えるエンコーダーがない）はカードが隠れ、アプリがペアリングするホストを提案します。**画面のない** PC でも、インストーラーが用意する署名済みの仮想モニター **「MoonlightWeb Virtual Display」** でカードが残ります（Mac は自分で作ります）。ARM 版 Windows は Microsoft 署名のドライバーしか受け付けないため、まだありません: 画面をつないだままにするか、HDMI ダミープラグを挿してください。仮想モニターはストリーム中だけ有効になり、終わるとディスプレイ構成が元に戻ります。Windows では画面より速く、実測したリフレッシュレートの整数倍で動きます: 実際は 119.872 Hz で動く「120 Hz」パネルなら 239.744 Hz、最大 330 Hz、合う倍数がなければ 240 Hz。PC が描いたものが早くストリームに届き（Intel や AMD の GPU で 6〜17 ms 短縮）、ストリームは画面のレートを保ち、両者のずれで映像が失われることもありません。キャプチャがそのレートを保てない PC は、次のストリームから画面本来のレートに戻ります。Windows では、**管理 › ストリームが他の画面をオフにすることを許可**にチェックを入れると、PC の画面（仮想ディスプレイでも実際の画面でも）をストリーミングしている間はその画面だけになります: 他の画面は暗くなってウィンドウはストリーミング中の画面に移り、終わると元に戻ります。まだ選んでいないすべてのブラウザーでオンになり、**設定 › ホストの他の画面をオフにする**でそのブラウザーだけオフにできます。カードはグレーで表示されたまま残ります。招待したゲストが画面をオフにすることはなく、別のストリームが動いている間もオフになりません。

**FPS を「自動」にすると、ストリームは画面より速くなれます。** ホストの映像が画面のリフレッシュより速く変わり、デバイスが追いつける場合、Windows ホストはストリームを最大 240 まで引き上げます。引き上げが続くのは、見える映像が新しくなっている間だけです: Ethernet の PC で 1〜14 ms、Wi-Fi の Mac で 3〜15 ms 新しくなります。遅れたデバイスは 3 秒以内に自分のレートに戻り、それを記憶します: その PC への次のストリームでは、最初の 15 分間は再挑戦しません。テレビは自分のレートを保ちます。

**Windows ホストのリズムがより安定しました。** フレームがディスプレイのリフレッシュにそろうようになりました。vsync で描画する画面（Mac、iPhone、iPad、テレビ、Firefox）では、2 分ごとに 30 秒ほど戻ってきていた小さなカクつき（少し早いフレームの次に少し遅いフレーム）がなくなりました: 以前はリフレッシュの 4〜6 % に影響していましたが、今は約 1 % で、これはゲームやページ自体によるものです。遅延とビットレートは変わりません。

**クリックがより早く映ります。** Windows ホストがディスプレイより遅いレートでストリーミングしている場合（240 Hz の仮想ディスプレイで 60 や 120 fps）、キー、クリック、パッドのボタンの直後のフレームは、ストリームの次の枠を待たずにすぐ送られます。60 fps のテストでは、クリックの映像が中央値で 5.8 ms 早く届き、20 ms 以内に映ったクリックは 18 % から 72 % になりました。1 回の操作につき約 3 フレーム分のコストがかかり、回線が混んでいるときは控えます。Windows の Chrome と Edge で **ティアリングを許可** にチェックが入っている場合（既定）に有効で、vsync で描画する画面はストリーム本来のリズムを保ちます。

**v0.3.1 との比較、同じマシンで**（RTX 5060 Ti の Windows ホスト、Ethernet の Windows クライアント、1080p で H.264、HEVC、AV1、60・120・240 fps）: 見える映像は 120 fps で 2〜5 ms 新しく、最も遅いフレームは 60・120 fps で 6〜13 ms 新しくなりました。クリックは全体で 3 ms、120 fps で 8 ms 早く映ります。エンコードとデコードの時間は同じで、ビットレートは 5〜10 % 高くなります。

**Wi-Fi で、映像が送り出しを待つ時間が減りました。** MoonlightWeb が動くホスト（Windows、Linux、macOS）は、2 つの確認応答の間に自分のネットワークスタックでフレームを止めておくことがなくなりました: Wi-Fi の Mac でクリックから映像まで約 8 ms 短縮、有線なら映像が 4〜6 ms 新しく届きます。Windows ホストは、Wi-Fi が再送を始めた瞬間に、遅延が見える前にビットレートを下げます。

**音がより早く届きます。** ブラウザーはすべての音を一律 60 ms 遅らせることをやめ、回線に必要な分だけ保持します。Wi-Fi の Mac の Chrome では、音が 15〜35 ms 早く鳴って映像により近づき、ブラインドテストでもノイズは増えませんでした。**Windows ホストのプチプチ音がなくなりました:** 以前のキャプチャは、少し遅れて届いた音の代わりに数ミリ秒の無音を入れていて、音楽中に 1 秒に 1〜4 回起きていました。今はその音を待つようになり、PC から出る音も 1〜2 ms 早くなりました。

**Wi-Fi で、ストリームが家の中のダウンロードより優先されます。** 映像とデータは Wi-Fi の映像キュー（AF41）、音声は音声キュー（EF）としてマークされます: 同じアクセスポイントでダウンロードが動いているテストでは、クリックの反応が 32〜40 ms 早く戻り、マークなしのストリームは数 Mbit/s まで落ちました。ストリーミング中に他のデバイス（ビデオ通話、ダウンロード）が困るようなら、管理ページで **ネットワーク上でストリームを優先する** のチェックを外してください: ストリームは他のデバイスと同じように並び、混んだネットワークでは映像が不安定になることがあります。

**Linux では、Steam が専用の画面を持ちます。** gamescope 3.16.22 以降（Fedora 43+、Arch、Bazzite、SteamOS、Ubuntu 26.10+）では、**Steam Big Picture** のカードが、ストリーミングするデバイスのサイズで Steam を専用の画面に開きます。デスクトップには触れません — X11 セッションも含みます。**管理 → この PC のアプリ** に登録したアプリもそこで開きます。

**ホストのアプリを、どの OS でも。** **管理 → この PC のアプリ** で、任意のプログラムやリンクにホスト上のカードを作れます: 名前、コマンド（`steam://open/bigpicture`、ゲームへのパス、`lutris lutris:rungameid/3`）、画像を指定します。Windows と macOS では、ストリーミングするデバイスのサイズの仮想ディスプレイ上に、デスクトップのユーザーとして開きます。Steam がインストールされていれば、MoonlightWeb をインストールまたはアップデートした後、Sunshine と同じように **Steam Big Picture** のカードが用意されます。Windows では Playnite のフルスクリーンモードも。ストリームが終わると、Sunshine と同じく Big Picture は仮想ディスプレイと一緒に閉じます。**終了** でも閉じます。Linux では、Steam がすでに動いていても、カードから Big Picture をストリームのディスプレイに呼び出せるようになりました。

<a id="stream-settings"></a>
### ストリームの設定

アプリ内のオーバーレイから: **ビットレート**（1〜150 Mbps または自動）、**解像度**（720p〜2160p）、\
**FPS**（15〜240）、**コーデック**（自動 / H.264 / HEVC / AV1 / **PyroWave（有線 LAN 専用）**、非対応の項目はグレー表示）、\
**HDR**、**4:4:4 クロマ**、**マウスのゲーミングモード**（ポインターロック）、パフォーマンス統計、アスペクト比。

**設定 → MoonlightWeb Host → 音声の取得元**（Windows 11 のホスト、既定は **すべてのアプリケーション**）: **自動** は、ストリーミング中の画面で使っているアプリの音だけを流すので、他のアプリの音はホストのスピーカーに残り、ストリームには入りません — 他の画面のアプリの音も届きません。音が出ているアプリを 1 つ選ぶこともできます: どこにいてもそのアプリの音が流れ、アプリを再起動しても戻ってきます。ストリーミング中の画面で Alt‑Tab するとそのアプリに切り替わります。タスクバーやデスクトップのクリックでは何も変わりません。アプリが閉じたりクラッシュしたりすると、別のアプリにフォーカスが移るまでストリームは無音になり、全体の音に戻ることはありません。ストリーム中は、追いかけているアプリの名前が項目に表示されます（*自動（フォーカス中のアプリ）— huntgame.exe*）。次のストリームから反映されます。

**設定 → ストリームを全画面で開始**（既定はオフ）にすると、すべてのストリームが全画面で開きます。iPhone の Safari ではバーが残り、ストリームがページいっぱいに広がります。ホーム画面に追加した MoonlightWeb は、どのみち全画面です。

**1 つのアプリを、ワンタップで。** ホストのメニューの **アプリのショートカット…**（タッチ画面では **ホーム画面にアプリを作成**）: アプリかディスプレイを選び、リンクをコピーするか、ブラウザーのメニューからページをホーム画面に追加します。アイコンにはアプリと PC の名前が付き、タップするとそのアプリがすぐ開きます。サインインや確認は、カードをタップしたときと同じです。リンクではアプリの名前が `#` の後ろにしかないので、途中のサーバーにどのアプリを開いたかは知られず、ホストをペアリングし直しても使い続けられます。マルチシートのホスト、ブース、ゲストでは使えません。

<div align="center">

| 映像の設定 | 詳細オプション |
|:---:|:---:|
| ![ストリームの設定](docs/screenshots/ja/settings.png) | ![詳細オプション（モバイル）](docs/screenshots/ja/advanced.png) |

</div>

<a id="controllers"></a>
### コントローラー

標準的なパッドはそのまま使えます。その他は [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB) から認識され、どのパッドも **設定 → コントローラー** でボタンを割り当て直せます。Windows + Chrome での動作確認:

| コントローラー | 接続 / モード | 結果 |
|---|---|---|
| Xbox One S コントローラー | Bluetooth | ✅ |
| Switch Pro コントローラー | USB‑C | ✅ |
| Switch Pro コントローラー | Bluetooth | ❌ ブラウザーが正しく読み取れない |
| GameSir X2 Lightning | — | ✅ |
| 8BitDo SN30 Pro | USB‑C（Xbox 360） | ✅ |
| 8BitDo SN30 Pro | Bluetooth、Start+X（Xbox One S） | ✅ |
| 8BitDo SN30 Pro | Bluetooth、Start+A（PS4） | ✅ |
| 8BitDo SN30 Pro | Bluetooth、Start+B（8BitDo） | ✅ |
| 8BitDo SN30 Pro | Bluetooth、Start+Y（Switch Pro） | ❌ ブラウザーが正しく読み取れない |
| Radiomaster TX12（EdgeTX） | USB ジョイスティック（HID） | ✅ 接続するだけで認識。他の EdgeTX/OpenTX のプロポも同様 |
| Logitech G923（Xbox One・PC 用） | USB、クライアントに G HUB | ✅ 接続するだけで認識 |

**ハンドルやプロポをそのままゲームへ**（コンピューターの Chrome または Edge、MoonlightWeb のネイティブホスト）: **設定 → コントローラー** で、ハンドルやプロポの行の **そのまま送る** をオンにするか（初回はブラウザーがデバイスを尋ねます）、ストリーム開始時の提案を受け入れます。するとゲームには Xbox パッドではなく本物のハンドルやプロポが見えます: すべての軸（クラッチも）、TX12 の 8 チャンネルすべて。フォースフィードバックは Windows と Linux のホストで動作し、ACC で G923 を使って確認済みです。USB PID に対応したハンドル（Moza、Simucube、Fanatec…）は Mac または Linux のクライアントから対応していますが（Windows からは不可）、まだ試していません。招待したプレイヤーは、共有の行で **ハンドル / プロポ** にチェックを入れたときだけ使えます。Linux のホストでは追加のインストールは不要です。Windows のホスト（x64）では、インストーラーが **MoonlightWeb Virtual HID** ドライバーを設定します: テストモードは不要で、セキュアブートもオンのままです（[詳細](docs/wiki/04-Frontend.md#49-wheels-and-radios-as-themselves)）。Mac のホストではできません。ホスト側でできない場合は、スイッチに理由と対処法が表示されます。Windows のホストでは、ゲームを実行したままストリームを止めて 10 分以内に新しく始めれば、ハンドルとフォースフィードバックはそのまま使えます。ホストで Medal を使う場合は、ゲームより先に Medal を起動してください: ゲームの後に起動すると、Medal を再起動するまでゲームのフォースフィードバックが効きません（[詳細](docs/wiki/04-Frontend.md#49-wheels-and-radios-as-themselves)）。

**コントローラーが手元にない？** タッチ画面では、ストリームに **画面上のコントローラー** があります: ゲームには普通の Xbox パッドとして見え、スティックは親指の下に来ます。パッドをつないでいないスマートフォンでは最初から接続された状態なので、ゲームはすでにコントローラーを認識していて、最初に押したときに画面に現れます。本物のコントローラーが現れると引っ込みます。ストリームのヘッダーにあるコントローラーのボタンか 4 本指タップで表示・非表示を切り替えられ、コントローラー中央のボタンでも同じです。長押しすると接続を外します。振動や、操作部の外を指で触ったときの動きは **設定 → 画面上のコントローラー** で設定します。**コントローラーをカスタマイズ…** ボタンで、縦向きと横向きそれぞれで各操作部の位置と大きさを変えたり、サイズと不透明度を設定したり、ボタンの名前を Xbox、PlayStation、Switch のパッドに合わせたりできます。ゲームパッドの権限を持つ招待プレイヤーは、自分のコントローラーのダイアログから選べます（[詳細](docs/wiki/04-Frontend.md#on-screen-controller)）。

詳細とテストの記録は [wiki](docs/wiki/04-Frontend.md#48-controller-compatibility) にあります。

<a id="on-a-tv"></a>
### テレビで

Android TV ボックスもテレビのブラウザーからクライアントになります — Mi TV と Freebox Player POP で **TV Bro** を使って確認済みです。ストリームはテレビのデコーダーとブラウザーが表示できるサイズに合わせられ — 「自動」ではそこで最大 720p にして遅延を最小にします — テレビのブラウザー自身の動画プレーヤーで表示されます: 全フレームが表示されます（ページ内で描画していたときは、テレビでは毎秒約 30 フレームが限度でした）。PC の損失補修つきのストリームでデコーダーが固まる場合（Freebox がそうです）はそれを検知し、キーフレームでストリームが復帰します: 一度だけで、そのテレビはそれを記憶します。\
**リモコンで:** TV Bro を **直接ナビゲーション** に切り替えます（リンクの上で OK を長押しして、十字キーのアイコンを選ぶ）。矢印キーでカード間を移動し、OK で起動します。ストリーム中は矢印キーと OK が PC に送られ、**OK の長押し** でストリームのメニュー（再開、マウス、統計、停止）が開きます: テレビのブラウザーは戻るボタンを自分用に使うためです。メニューの **マウス** でリモコンが PC のマウスになります: 矢印キーでポインターを動かし、OK でクリック、Ch+ / Ch− でスクロール。テレビにペアリングしたパッドでもページを操作でき、**Select + Start + LB + RB** で同じメニューが開きます。\
**TV Bro 自身のカーソル**（既定のモード）では、画面の端でページがスクロールし、ストリーム中のクリックはカーソルの真下に届きます。どのページにも画面上の出口（✕、閉じる）があります。テレビの「自動」より高い設定（Mi TV で 1080p60）を指定すると、起動時にそう表示され、指定どおりにストリーミングします。

**PC の証明書を受け付けないテレビのブラウザー** は、そのアドレスを `lan_http_clients` に登録すると、家庭内のネットワークでプレーンな HTTP でページを開けます（[方法と、その意味](docs/wiki/06-Security.md#65b-plain-http-for-listed-tvs)）。テレビには QR コードと短いコードが表示され、テレビで PIN を入力することはありません。入れるのは管理者、または管理ページで許可している間は、この PC とペアリング済みの家のどのデバイスでもよく、2〜12 時間（既定は 8 時間）です。

---

<a id="other-hosts-it-can-pair-with"></a>
## ペアリングできる他のホスト

ネイティブエンジンがストリーミングするのは **MoonlightWeb が動いているマシン** です。Moonlight‑Web は完全な GameStream クライアントでもあり、他のホストは組み込みの `moonlight-common-c` を通じてペアリング・ストリーミングされます。

```
  MoonlightWeb server (C++/Qt)                   A paired host on your LAN
┌─────────────────────────────────┐  HTTPS   ┌──────────────────────────────┐
│  moonlight-common-c (embedded)  │◄────────►│  GameStream API              │
│  RTSP / RTP / ENet  →  relay    │   RTSP   │  /serverinfo /applist /pair  │
│  re-packetised onto WebRTC      │◄════════►│  GPU encoder                 │
└─────────────────────────────────┘  RTP/UDP └──────────────────────────────┘
```

| ホスト | 概要 | ペアリング方法 |
|---|---|---|
| **[Sunshine](https://github.com/LizardByte/Sunshine)** · **Apollo** | GameStream の標準的なホストと、そのフォーク | mDNS または IP で。MoonlightWeb が表示する PIN をホストの Web ページに入力します。 |
| **[Wolf](https://games-on-whales.github.io/wolf/)**（Games‑on‑Whales） | コンテナ型のホスト: プロフィール、Docker のカタログ、ロビー、協力プレイ | 自動: MoonlightWeb が Wolf の `/api/v1` を通じて PIN を送ります。デバイスごとに 1 つの証明書なので、2 人のプレイヤーは 2 つのクライアントになります。 |
| **MultiSeat** | 1 台の Windows マシンを独立したシートに分割し、それぞれが自分の Apollo を持つ | シートは MultiSeat の API で用意され、それぞれ個別にペアリングします。 |

**Sunshine と Apollo では、Moonlight と同じく「停止」してもゲームは動いたままです。** カードには **実行中** と表示されます: クリックすると再開、**終了** で閉じます。実行中に別のアプリを起動しようとすると、先に確認されます: 終了して起動するか、代わりに再開するか。**設定 → ストリーム停止時にアプリを終了** で以前の動作に戻せます。Sunshine が切り離して起動したゲーム（たとえば Steam からの起動）は、「終了」しても残ります: Sunshine がもう追跡していないためで、Moonlight でも同じです。

> ⚠️ MultiSeat のシートごとのストリーム経路は、**まだ通しでテストしていません**: シートを用意するには空いている Windows セッションが必要で、テスト環境では用意できないためです。

MoonlightWeb をフロントエンドとしてだけ使いたい場合は、[`server.json`](#advanced-config--serverjson) で `"native_host_enabled": false` にすると、このマシンのカードが隠れます。

---

<a id="session-sharing"></a>
## セッション共有

**共有ボード** で、最大 4 人をセッションに招待できます。それぞれが自分のストリーム、解像度、ビットレートを持ちます。実行中のストリームの **共有** ボタンか、まだ何もストリーミングしていないときはホストの ⋯ メニューから開きます（その場合、最初のゲストの PIN でアプリが起動します）。

![共有ボード — 誰を招待して、何を許可するか](docs/screenshots/ja/share.png)

プレイヤーの行ごとに **リンクと 6 桁の PIN** が発行されます。別々に送ってください: リンクだけでは何も開きません。

| レベル | できること |
|---|---|
| **視聴者**（既定） | 見る・聞く |
| **ゲーマー** | 見て、ゲームパッドでプレイする |
| **デスクトップ** | 見て、あなたの PC のキーボードとマウスを使う |
| **フル** | すべて — ゲームパッド、キーボード、マウス |

| ![視聴者のストリーム — 見て聞くだけ](docs/screenshots/ja/share_viewer.png) | ![フルコントロール — ゲストがキーボードとマウスを操作](docs/screenshots/ja/share_fullcontrol.png) |
|---|---|
| **視聴者** は見て聞くだけです。 | **フルコントロール** ではキーボードとマウスを渡します。 |

- **レベルはゲーム中に変えられます**。ゲストが押していたキーは離されます。権限はサーバー側で強制されます。
- **クリップボード:** **フル** レベルのゲストは、あなたの PC のテキストクリップボードを共有します。PC でコピーされたテキストを受け取り、PC に貼り付けることもできます。ほかのレベルでは共有されません。
- Windows ホストの **管理者ウィンドウ**（管理者として開いたコンソール、管理者として実行したゲーム）は、`server.json` で開放しない限りゲストには閉じたままです（[方法とリスク](docs/wiki/06-Security.md#64c-invited-players-and-administrator-windows)）。
- **1 つの招待に 1 台のマシン。** 最初に PIN を入力したデバイスがリンクの持ち主になり、他からの試みは拒否されてボードに表示されます。
- **再生成** で新しいリンクと PIN が発行され、古いものは切断されます。
- **リンクのアドレス**: 自動（入口リンク、PC にインターネットアクセスがなければ LAN）、またはボードからホストごとに LAN、Tailscale、別のネットワークに固定できます。
- **有効期間:** 1 時間、4 時間、8 時間、24 時間、48 時間、無制限。行を閉じるか、停止を押すか、時間切れになるまで、ゲストは再参加できます。
- リンクが有効な間は **あなたの画質は固定** され、自動調整がゲストのいる間にストリームを再起動することはありません。
- **停止** では選べます: **退出**（ゲームとプレイヤーは続行）か **すべて停止**。
- **PIN を 10 回間違える** と招待は破棄され、失敗した試みはログイン禁止のカウントにも入ります。
- 別の場所で動いたままのセッションは、ホストのカードの **⋯ → セッションを停止** で終了できます。

> セッション共有はビルド時のスイッチです（`backend/src/server/ShareManager.h` の
> `kSessionSharingEnabled`）。オフにすると、共有のルートはすべて
> 404 を返し、UI に入口も表示されません。

### 1 つのストリームに複数のデバイス

既定はオンです。この PC とペアリング済みのデバイスが、別のデバイスがストリーミング中のアプリを開くと、それを終わらせる代わりに **そのストリームに参加** でき、オーナーには確認されずに参加します。先に PIN を求めるには、下の **ストリーム参加 PIN** をオンにします。この機能をオフにするには、`server.json` で `"multi_session_enabled": false` にして、再起動します。誰のストリームも奪われません: 停止すると抜けるだけで、アプリは最後の 1 台が抜けたときに終わります。参加したデバイスは、オーナーの設定に合わせた共有のストリームを 1 つ見ます。

プレーン HTTP の TV も、ペアリング済みのデバイスが入れたあとなら、実行中のストリームに参加できます。新しいデバイスは、管理者だけでなく、ペアリング済みのどのデバイスからも QR コードと短いコードで入れられ、その許可は数時間（既定で 8 時間）続きます。

**ストリーム参加 PIN**（`"multi_session_pin": true`）: 管理ページに 4 桁のコードが、スイッチ、**再生成**、**コピー** とともに表示されます（`--join-pin`、`--new-join-pin` でも）。オンの間は、管理者のもの以外のデバイスがストリームを始めるか参加するときに、コードが求められます。オンにする前に [何を許すことになるか](docs/wiki/06-Security.md#64d-several-devices-on-one-stream) を読んでください。

---

<a id="install"></a>
## インストール

**[最新リリース](https://github.com/linckosz/moonlight-web/releases/latest)** か、適切なファイルを選んでくれる **[moonlightweb.top](https://moonlightweb.top/ja/#download)** からインストーラーを入手してください。スクリーンショット付きのガイド: [Windows](https://moonlightweb.top/ja/guides/windows.html) · [macOS](https://moonlightweb.top/ja/guides/macos.html) · [Linux](https://moonlightweb.top/ja/guides/linux.html)。

> ✅ **他に何もインストールしません。** **ゲーミング PC に** インストールする — 設定はそれだけです。

> ℹ️ **LAN 上の別のマシン**（NAS、ミニ PC、コンテナ）でも動き、ペアリングしたホストをストリーミングできます。その場合ネイティブエンジンは使いません。

<a id="windows-10--11"></a>
### Windows 10 / 11

**`MoonlightWeb-installer-<version>-win-x64.exe`**（ARM デバイスでは `-win-arm64.exe`）。ウィザード（English / Français / 简体中文）がすべて行います:

| ステップ | 内容 |
|---|---|
| **インストール** | アプリ、スタートメニューとデスクトップのショートカット、ファイアウォールのルール、任意で **ログオン時に起動**。 |
| **ゲームパッドドライバー** | ViGEmBus を自動でインストール — ブラウザーのゲームパッドがこの PC で本物のコントローラーとして見えるようにするものです。 |
| **インターネットリンク** | 任意（既定はオフ）: リモートでのストリーミングを許可します（UPnP でセッションごとにルーターのポートを開く）。 |
| **チェックリスト** | 進行状況を表示し、最後に管理ページを開きます。 |

Sunshine は（2026 年 9 月以降）インストールされなくなりました。既存の Sunshine は、他のホストと同じように検出・ペアリングされます。

**アップデート:** インストーラーを再実行するか、アプリ内のボタンを使います（UAC の確認なし）。設定とペアリングは保持されます。\
**サービス（任意）:** `backend/packaging/windows/install-service.bat` で NSSM を使ったセッション 0 のサービスをインストールします。

<a id="macos-apple-silicon"></a>
### macOS（Apple Silicon）

**`moonlightweb-<version>-macos-arm64.pkg`** — `/Applications` にインストールされ、任意で **ログイン時に起動** できます。

`.pkg` は公証されていないため、ダウンロードしたものは Gatekeeper にブロックされます。次のどちらかのコマンドなら、確認なしでインストールできます:

```sh
brew install --cask linckosz/tap/moonlightweb
curl -fsSL https://moonlightweb.top/install.sh | bash
```

macOS 15 以降でダウンロードしたファイルの場合: *システム設定 → プライバシーとセキュリティ → **このまま開く***、または `xattr -dr com.apple.quarantine ~/Downloads/moonlightweb-*.pkg`。

⚠️ 初回起動時に *プライバシーとセキュリティ → 画面収録* で **MoonlightWeb** を許可してください。セットアップページ（`https://localhost/setup`）がその画面を開いてくれます。\
*Intel Mac:* ビルド済みのパッケージはありません — [ソースからビルド](#fork--build)してください。

<a id="linux-x64"></a>
### Linux（x64）

**コマンド 1 つで、アップデートも込み:**

```sh
curl -fsSL https://moonlightweb.top/install.sh | bash
```

署名付きの **APT** または **DNF** リポジトリを追加するので、MoonlightWeb はシステムと一緒にアップデートされ、GNOME ソフトウェア、KDE Discover、App Center にも表示されます。Arch は AUR の [`moonlightweb-bin`](https://aur.archlinux.org/packages/moonlightweb-bin) を使います。手動での設定: [Linux ガイド](https://moonlightweb.top/ja/guides/linux.html#one-line-install)。

パッケージを直接インストールすることもできます。どれも **自己完結型**（Qt と OpenSSL を同梱）で、`/opt/moonlightweb` にインストールされ、ファイアウォールのポート（80/tcp、443/tcp、48550‑48573、会議用ポート 3478‑3481・5349‑5352 を UDP と TCP で、46000‑46031/tcp）を開いてアプリを起動します。これらのルールはパッケージのもので、アンインストールすると一緒に消えます。同じポートに自分のルールを作るなら、アンインストール後も残るよう別の形（単一のポートや送信元の指定）にしてください。

| ディストリビューション | パッケージ | コマンド |
|---|---|---|
| **Debian · Ubuntu · Mint · Pop!\_OS · elementary · Zorin · Kali** | **`.deb`** | `sudo apt install ./moonlightweb-<ver>-linux-x64.deb` |
| **Fedora · RHEL · CentOS Stream · Rocky · Alma · Nobara** | **`.rpm`** | `sudo dnf install ./moonlightweb-<ver>-linux-x64.rpm` |
| **openSUSE · SLE** | **`.rpm`** | `sudo zypper install --allow-unsigned-rpm ./moonlightweb-<ver>-linux-x64.rpm` |
| **Arch · Manjaro · EndeavourOS · SteamOS · Bazzite · その他** | **`.AppImage`** | `chmod +x moonlightweb-<ver>-x86_64.AppImage && ./moonlightweb-<ver>-x86_64.AppImage` |

> 💡 **Debian/Ubuntu では `.deb` がおすすめです。** AppImage には `chmod +x` と **FUSE 2** が必要です
> （`sudo apt install libfuse2t64`、24.04 より前は `libfuse2`）。

> ⚠️ **このマシン自身をストリーミングするには、`.deb`、`.rpm`、AUR のパッケージを使ってください。** 画面キャプチャには
> AppImage では保持できないファイルケーパビリティが必要で、AppImage はペアリングしたホストのストリーミングだけです。

**他に何もインストールしません。** キャプチャは **KMS**（ゼロコピーの DMA‑BUF → VA‑API または Vulkan Video）、コンポジターが要求する場合は **ScreenCast ポータル** を使います。音声は PipeWire から、入力は `uinput` を通ります。初回起動時に `https://localhost/setup` が開きます。

**自動起動** は XDG の autostart エントリを使います。画面のないサーバーでは
[`backend/packaging/systemd/`](backend/packaging/systemd/) の systemd ユニットを使ってください。

<a id="docker--servers-nas-boxes-and-mini-pcs"></a>
### Docker — サーバー、NAS、ミニ PC

GHCR に公式の **`linux/amd64` + `linux/arm64`** イメージがあります。ゲーミング PC と同じ LAN にある、画面のないマシン（Raspberry Pi、N100、NAS）向けです。

```sh
docker run -d --name moonlightweb \
  --network host \
  --cap-drop ALL --cap-add NET_BIND_SERVICE \
  -v mw-data:/data \
  --restart unless-stopped \
  ghcr.io/linckosz/moonlight-web:latest
```

```sh
docker exec moonlightweb moonlightweb --new-pin        # required — see below
docker exec -it moonlightweb moonlightweb --set-admin-password
docker exec moonlightweb moonlightweb --status         # URLs, PIN, internet state
```

次に **`https://<サーバーの IP>`** を開き、自己署名証明書を受け入れます。
Compose ファイル: [`docker/docker-compose.yml`](docker/docker-compose.yml)（ホストネットワーク）と
[`docker/docker-compose.bridge.yml`](docker/docker-compose.bridge.yml)（ポートの公開、注意点あり）。

> ⚠️ **PIN と管理者パスワードを設定してください。** コンテナはローカルのブラウザーから開かれることがないため、
> これらがないとページはログインの壁の向こうのままで、管理ページも開けません。

| | |
|---|---|
| **タグ** | `latest` · `0.5.0` · `0.5` · `sha-<commit>`。リリースのタグだけです — `edge` もナイトリーもないので、`latest` が開発途中になることはありません。 |
| **開けるポート** | **443/tcp**（Web UI とシグナリング）と **80/tcp**（HTTP→HTTPS のリダイレクト）。WebRTC のメディアは **48550‑48573/udp** を使います（すべてのストリームがその中の 1 つのポートを共有し、インターネットアクセス時は会議用ポートも 1 つ）。UPnP の有無は問いません。GameStream のホストへは *外向き* に 47989/47984/47990 tcp、47998‑48000 udp、48010 tcp/udp で接続します。 |
| **ボリューム** | `/data` — 設定、TLS の素材、ペアリングしたホスト、**クライアントの ID**。失うとすべてのホストのペアリングが解除されます。 |
| **環境変数** | `MW_HTTPS_PORT` · `MW_HTTP_PORT` · `MW_UPNP` · `TZ` |
| **GPU** | **不要です。** ペアリングしたホストがエンコードし、ブラウザーがデコードします。`/dev/dri`、`/dev/input`、特権コンテナはいりません。 |

> ⚠️ **`--network host` を使ってください。** WebRTC、mDNS の検出、UPnP はどれもブリッジで止まります。ブリッジ用の
> ファイルでも動きますが、ホストは IP で追加する必要があり、ストリームが TCP にフォールバックすることがあります。

**このイメージは画面をホストできません**: 代わりにホストのページからゲーミング PC を追加してください。

ポート、ボリューム、バックアップ、非 root、systemd、トラブルシューティングなどの完全なリファレンス: **[`docker/README.md`](docker/README.md)**。

<a id="first-launch-all-platforms"></a>
### 初回起動（全プラットフォーム）

1. サーバーは **トレイアイコン** 付きで起動し、セットアップまたは管理ページを開きます。
2. 最新の Chrome / Edge / Safari で **`https://localhost`** を開きます。
   - 既定のポート: **HTTP :80**（リダイレクト）と **HTTPS :443**。
   - 証明書は **自己署名** です — ブラウザーの警告を受け入れてください（LAN では普通のことです）。
3. **このマシンはもう一覧にあります** — ディスプレイをクリックしてストリーミング。LAN 上の別のデバイスからは `https://<PC の LAN の IP>`。外からは [インターネットアクセス](#internet-access) を参照してください。別のマシンをストリーミングするには、[ペアリング](#other-hosts-it-can-pair-with)します。

自分でビルドしたい場合は [フォークとビルド](#fork--build) を参照してください。

---

<a id="video-enhancement-bonus"></a>
## 映像補正（おまけ）

ブラウザー側で GPU を使って映像を補正します（WebGL2、HDR と iPhone では WebGPU）: **MoonlightWeb 独自のアップスケーラー** で、FSR1 並みのシャープさを SGSRv1 より低いコストで実現し、シャープ化は拡大率に合わせて調整されます。ストリームの解像度と画面の解像度が違うときに、よりシャープに見せるためのものです。

このアップスケーラー **MWSR** は MIT ライセンスで、他のプログラム向けに [`mwsr/`](mwsr/README.md) にまとめてあります: WebGPU、WebGL2、Direct3D、Metal のシェーダー、mpv 用の libplacebo フック、C++ ヘッダー、パラメーターと使用例。MoonlightWeb と同じく 2 つのモードがあります: 既定のパフォーマンスと、アップスケール後にシャープ化をかける品質（オンにして使う）。自分の GPU で FSR1、NIS、SGSR1 と比べてみてください: [moonlightweb.top/mwsr](https://moonlightweb.top/mwsr/)。

<div align="center">

![映像補正 — 720p を 1440p にアップスケール](docs/screenshots/ja/video_enhancement.gif)

</div>

---

<a id="admin-page"></a>
## 管理ページ

**管理** ページでサーバー自体を設定します。ローカルのマシンで開けます（`https://localhost/admin`、またはトレイアイコン → *サーバー設定*）。別のデバイスからは、**リモート管理** のパスワードを設定した後だけ開けます: LAN から、またはそれにもチェックを入れれば入口リンク経由で。\
それ以外の `/api/admin/*` へのリクエストは **403** になります。

管理できるもの: 管理用 **PIN**、アクティブな **セッション**、HTTP/HTTPS の **ポート**、**転送方式**（WebRTC/WSS）、**インターネットアクセス**、**証明書トークン**。

<div align="center">

![トレイアイコン → サーバー設定 から管理ページを開く](docs/screenshots/ja/localhost.png)

</div>

<a id="internet-access"></a>
### インターネットアクセス

**インターネットアクセスは任意で、既定はオフです。** オンの間、サーバーは:

1. STUN で **グローバル IP を検出** し（まず私たちの `stream.moonlightweb.top:3478`、次に Google/Cloudflare）、CGNAT や二重 NAT を報告します。LAN のストリームでは STUN は一切使いません。
2. **UPnP でルーターのポートを開きます**: ストリームの枠ごとに 1 つ、次のストリームまで保持（招待したプレイヤーの分は、その人が抜けると閉じます）、さらに入口リンクのトンネル用に最大 4 つ。2 つのピアはお互いのグローバル IP を知ります。

何も公開されません: **DNS レコードも証明書もなく、80 番ポートは閉じたまま**。オフにすると入口リンクはすぐに閉じ、次のストリームからグローバルアドレスを通知しなくなります。すでに開いたルーターのポートは、MoonlightWeb を終了するまで割り当てられたままです。

**リモートアクセス。** PC は紹介サーバーへの外向きの接続を 1 本保ち、`https://stream.moonlightweb.top/「id」`（管理ページとトレイに表示）でアクセスできます。訪問者にはアクセス PIN も必要です。

ブラウザーは数キロバイトの入口ページを読み込み、あなたのマシンへ直接 WebRTC を開き、その ID キーを確認してから、その接続を通じてインターフェースと API を読み込みます。映像がサーバーを通ることはありません。入口ページは [1 バイト単位で公開](https://app.moonlightweb.top) され、[定期的に検証](.github/workflows/bootstrap-watch.yml) されています。

**v0.2.4 以前からのインストール** は `「id」.moonlightweb.top` のサブドメインと転送を保持します。v0.2.x で登録されたサブドメインは **2027 年 1 月より前** に切られることはありません。それ以降は、それぞれ現在の証明書が切れるまで使えます。

<div align="center">

![管理ページ — インターネットアクセスとサーバーの設定](docs/screenshots/ja/admin.png)

</div>

**起こりうる制限:** UPnP が無効（メディア用ポート 48550‑48573 を手動で転送してください）、CGNAT/二重 NAT（検出して報告します — ポート転送は効きません）、または別のデバイスがすでにポートを割り当てている場合。

---

<a id="architecture"></a>
## アーキテクチャ

```
      BROWSER (any device, anywhere)                RENDEZVOUS SERVER
 ┌────────────────────────────────────┐        ┌────────────────────────────┐
 │  Entry page (a few KB)             │ https  │  stream.moonlightweb.top   │
 │  Web App (Vanilla JS)              │◄──────►│  · serves the entry page   │
 │  Video : WebCodecs + WebGPU        │  SDP   │  · passes SDP / ICE along  │
 │  Audio : Opus / WebRTC track       │  ICE   │  · never sees your video   │
 │  Input : kbd / mouse / gamepad     │        └─────────────┬──────────────┘
 │  Video Enhancement (GPU)           │                      │ ONE outgoing
 └─────────────────┬──────────────────┘                      │ connection,
                   │                                         │ held open by
                   │  WebRTC — peer to peer, DTLS encrypted  │ your PC. No
                   │  video · audio · input · the whole REST │ open port, no
                   │  API. TCP fallback if UDP is blocked.   │ DNS record.
                   ▼                                         ▼
 ┌────────────────────────────────────────────────────────────────────────┐
 │  YOUR GAMING PC — MoonlightWeb server (C++/Qt)                         │
 │  HTTP :80 → HTTPS :443 · static files · REST API · session manager     │
 │                                                                        │
 │  ┌──────────────────────────────┐    ┌──────────────────────────────┐  │
 │  │  NATIVE ENGINE (default)     │    │  moonlight-common-c          │  │
 │  │  capture  DXGI · WGC         │    │  for the hosts you PAIR with │  │
 │  │           KMS · ScreenCast   │ or │  RTSP / RTP / ENet  ────────►│  │
 │  │           ScreenCaptureKit   │    │  Sunshine · Wolf · MultiSeat │  │
 │  │  encode   NVENC · AMF · QSV  │    └──────────────────────────────┘  │
 │  │           VA-API · VideoTB   │                                      │
 │  │  audio    WASAPI · PipeWire  │    zero-copy: capture → encode →     │
 │  │           SCK tap   → Opus   │    fragment → DTLS → browser         │
 │  └──────────────────────────────┘    (no loopback, no RTP, no FEC)     │
 └────────────────────────────────────────────────────────────────────────┘
```

サーバーは **Web サーバー**（フロントエンド + REST API）であり、自分のマシン用の **ストリーミングエンジン** であり、ペアリングした GameStream ホストへの **ブリッジ** でもあります。映像と Opus 音声は **WebRTC** でブラウザーに届き、**WSS** へのフォールバックもあります。

**ランデブーサーバーは紹介するだけで、中継はしません。** 入口ページの後は、すべてがピアツーピアで流れます。LAN では `https://<PC の LAN の IP>` で、ランデブーサーバーを完全に飛ばせます。そのドメインは [`deploy/powerdns/`](deploy/powerdns/) の DNS スタックで運用されています — あなたの寄付が支えているサーバーです。

ペアリングしたホストへの入力は、GameStream の要件どおり **ENet** 上で AES‑128‑GCM で暗号化されます。ネイティブエンジンは DTLS だけを使います。

---

<a id="advanced-config--serverjson"></a>
## 詳細設定 — `server.json`

ほとんどの設定は UI にあり、**サーバー側** の `server.json` に保存されます:

| OS | パス |
|---|---|
| **Windows** | `%APPDATA%\MoonlightWeb\MoonlightWeb\server.json` |
| **macOS** | `~/Library/Application Support/MoonlightWeb/MoonlightWeb/server.json` |
| **Linux** | `~/.local/share/MoonlightWeb/MoonlightWeb/server.json` |

0.5.0 まではこのファイルの名前は `settings.json` でした。0.5.1 は最初の起動時にそれを `server.json` にコピーし、以後はそちらを読みます。`settings.json` はそのまま残ります。

UI にない主なキー: `domain`（独自の FQDN）、`cert_pem` / `cert_key`（自分の証明書。パスまたは環境変数名）、`audio_time_stretch`、`latency_flag_enabled`、`keyboard_layout_fidelity`、`keyboard_debug`、`http_port` / `https_port`、`stun_server`、`update_relay_enabled`、`session_metrics_enabled`、`session_location_enabled`、`metrics_consent`、`native_host_enabled`、`share_guests_admin_windows`、`share_in_booth_mode`、`booth_stream_pin`（未確定、変わる可能性あり）、`remember_me_days`、そして管理者による上限 `max_allowed_frame_rate`、`max_allowed_bitrate`（Mbps）、`max_allowed_stream_resolution`（`"1920x1080"`）。どの視聴者の設定もこれを超えられません（`0` = 上限なし。`moonlightweb --max-allowed-frame-rate 60` などでも設定可）。\
手動で編集した後はサーバーを再起動してください。すべてのキーは [設定リファレンス](docs/wiki/07-Settings-Reference.md) で説明しています。

`keyboard_layout_fidelity`（既定 `"auto"`）は、ホストがキーの位置ではなく **あなたの** キー配列で入力された文字を打つタイミングを決めます。`"auto"` はデスクトップのマウスモードではあなたの文字を打ち（AZERTY キーボードで `azerty` と打つと QWERTY のホストでも `azerty` と表示）、ゲーミングモードではキーの位置で操作するので、移動キーや武器スロットはずれません。`"always"` はゲーム中もあなたの文字を保ちます。`"never"` は Moonlight と同じく、どこでも位置を送ります。どのキーも本物のキー入力のままです。**MoonlightWeb のホスト** は AltGr や Mac の Option レイヤーも含めすべてのキーを補正し、**Sunshine の Windows ホスト** は文字を補正し、Sunshine の macOS・Linux ホストと Wolf は位置のままです。ショートカットは文字を保ち（Ctrl+A はホストの A）、それ以外のキーは位置で送ります（Ctrl+1 は Ctrl+1 のまま）。テンキーは常にそうです。0.4.0 の `true` や `false` は `"always"` や `"auto"` になります。

`keyboard_debug`（既定 `false`、手動で追加）は、表示できる各キーがどう解決されたかを、2 つの判定とともにログに記録します: **メモ帳**（入力された文字）と **ゲーム**（物理キー）。ログには入力した内容が残るため、ロック画面や UAC の確認画面がキーボードを持っている間は何も書きません。診断が終わったら削除してください。

`native_host_enabled`（既定 `true`）は、このマシンをホストとして表示します。MoonlightWeb を Sunshine、Wolf、自作環境のフロントエンドとしてだけ使うなら `false` にします。エンジンはインストールされたままです。

<a id="update-check--version-counts"></a>
#### アップデートの確認とバージョンの集計

公式ビルドは数時間ごとに `https://updates.{MW_DOMAIN}` を通じてアップデートを確認します。これは GitHub のリリースのミラーで、集計するのは **バージョン、OS、アーキテクチャ** だけです。

`"update_relay_enabled": false` にすると GitHub に直接問い合わせ、何も報告しません。`MW_NO_TELEMETRY=1` で確認自体を無効にできます。自分でコンパイルしたビルドはミラーを使いません。

<a id="session-counts"></a>
#### セッションの集計

ストリームの開始時と終了時に、公式ビルドはその **形** を `https://metrics.{MW_DOMAIN}` に送ります: 解像度、フレームレート、コーデック、HDR/4:4:4、ビットレートの帯域、バックエンド、転送方式、LAN かインターネットか、デバイスの種類、オーナーかゲストか、時間。

送らないもの: ホスト名、アカウント、ペアリングの ID、**起動したアプリケーション**、アドレス（毎日変わるハッシュだけを保持）。どの値も数値か決まった単語です。

<a id="error-reports"></a>
#### エラーレポート

ストリームがエラーの後に終わったり失敗したりすると、公式ビルドは同じアドレスに短いレポートを 1 つ送ります: ホストと、関わったブラウザーのページのエラー行（ログ全体ではありません）、ビルド、ストリームの形、終わり方。各行はまず **ログをダウンロード** と同じ消去処理を通り、アドレス、マシン名やユーザー名、キー、リンク、アプリのタイトルが取り除かれます。送るのは最大 15 分に 1 回、保存は最大 90 日。ゲストのページは、ページ下部のチェックボックスが入っている間だけ自分のエラーを送ります。

<a id="no-question-is-put-to-you-and-you-can-switch-it-off"></a>
#### 確認は求められず、オフにもできます

どちらの集計も誰かを特定するものではなく、エラーレポートは先に消去処理を通り、視聴者のデバイスには何も書き込まないため、同意のバナーはありません。

**設定 → プライバシー** に送る内容が一覧になっていて、すぐにオフにできます。他は何も変わりません。サインインしたすべてのユーザーが見られ、ゲストは参加ページの **Cookie** ボタンから見られます。変更できるのはローカルのセッションだけです。

内部的には、このスイッチは `"session_metrics_enabled"`（エラーレポートもこれに従います）と `"update_relay_enabled"` を書き込みます。`MW_NO_TELEMETRY=1` は両方より優先されます。残っている `metrics_consent` は無視されます。

<a id="where-a-session-came-from"></a>
#### セッションの接続元

管理ページのセッション一覧には、**訪問者の** IP を `ipwho.is` に送って調べた都市と国を表示できます。`"session_location_enabled": true` にしない限り **オフ** で、プライベートアドレスは決して送りません。

<a id="ssl--your-own-domain--certificate"></a>
### SSL — 自分のドメインと証明書

LAN ではサーバーは **自己署名** 証明書を使います。本物の名前と証明書を使うには、`server.json` で設定します:

```json
{
  "domain":   "stream.mydomain.com",
  "cert_pem": "C:/path/to/fullchain.pem",
  "cert_key": "C:/path/to/privkey.pem"
}
```

証明書の **CN は** `domain` **と一致する必要があります**。自動更新は **されません**。\
DNS（`A`/`CNAME`）をあなたの IP に向け、**TCP 443 をこのマシンに転送** するのはご自身で行ってください。

<a id="behind-a-reverse-proxy"></a>
### リバースプロキシの後ろで

別の Web サーバーがあなたの名前（上の `domain`）で応答し、リクエストを MoonlightWeb に渡す場合は、元の `Host` を保ち、訪問者のアドレスを渡し、WebSocket 接続を通すようにしてください。**nginx** の場合:

```nginx
location / {
    proxy_pass https://127.0.0.1:8443;          # the port MoonlightWeb listens on
    proxy_http_version 1.1;
    proxy_set_header Host $host;
    proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;
    proxy_set_header Upgrade $http_upgrade;
    proxy_set_header Connection "upgrade";
}
```

**Apache** では `ProxyPreserveHost On` のままにし（`X-Forwarded-For` は自動で付きます）、`ProxyPass` の行に `upgrade=websocket` を加えます。**Caddy** の `reverse_proxy` は `Host` を保ち `X-Forwarded-For` も自動で付けるので、追加の行は不要です。

---

<a id="fork--build"></a>
## フォークとビルド

**CMake** によるクロスプラットフォームのビルド — 唯一の正式なビルドシステムです（qmake は削除済み）。
CMake は clangd や IDE 用の `compile_commands.json` も生成します。

```bash
git clone https://github.com/linckosz/moonlight-web.git
cd moonlight-web
git submodule update --init --recursive   # moonlight-common-c, qmdnsengine, libdatachannel...

# Windows (MSVC) — detects VS 2022 + Qt, configures Ninja, builds Release:
cmd //c backend/build_msvc.bat
# Linux / macOS — same, via CMake (Ninja if available):
./backend/build.sh
#   …or the raw CMake call the scripts wrap:
#   cmake -S backend -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j

./build/MoonlightWeb   # Windows: build\MoonlightWeb.exe → open https://localhost
```

> どちらのスクリプトも初回実行時に git のサブモジュールを自動で初期化し、バイナリを `build/` に置きます。
> CMake が Qt を見つけられない場合は `-DCMAKE_PREFIX_PATH=<Qt kit>` を渡すか（または `QTDIR` を設定）、たとえば `C:/Qt/6.11.0/msvc2022_64` を指定します。

👉 **開発環境の完全なセットアップ** — ツール、Qt のコンポーネント、**Qt Creator** のキット、フロントエンドのテスト、PR の流れ — は **[CONTRIBUTING.md](CONTRIBUTING.md)** にあります。

<a id="lanonly-dev-environment-for-a-fork-with-claude-code"></a>
### フォーク用の LAN 専用開発環境（Claude Code を使う）

**[`CLAUDE-LAN-DEV-SETUP.md`](CLAUDE-LAN-DEV-SETUP.md)** は **Claude Code（Opus）** 向けのセットアップ計画で、1 台の PC に完全な開発環境を作ります。**Windows 11 Home も含め**、VM、Docker、ドメイン、インターネットアクセスは不要です。インスタンスは `MW_LAN_ONLY=1` で動き、LAN 上で IP を使ってアクセスします。

1. リポジトリをフォークし、**自分のフォーク** をクローンして、そのルートで **Opus** の **Claude Code** を起動します。
2. こう頼みます: *「CLAUDE-LAN-DEV-SETUP.md を読んで、LAN 専用の開発環境をセットアップして。」*
3. Claude がツールチェーンをインストールし（先に確認します）、ビルドして、`--dev` のインスタンスを起動し、テストを一度実行します。
4. ファイルの最後には、日々の作業用の **短いプロンプト** があります — *「再ビルドして再起動して。」*、*「PR 用のテストを全部実行して。」*、*「upstream と同期して。」*、*「PR を開いて。」*

Linux と macOS でも動きます。違いはファイルに書いてあります。

**DNS スタック（ランデブーサーバー）。** [`deploy/powerdns/`](deploy/powerdns/) は、フォークが自分のユーザー向けに運用できる、すぐ使える Docker スタック（dnsdist + PowerDNS + Caddy）です。v0.2.x のインストールのサブドメインも提供しています: **2027 年 1 月より前** に切られることはありません。それ以降は、それぞれ現在の証明書が切れるまで使えます。\
小さな Linux VM に `sudo ./install.sh` でインストールし、53（UDP/TCP）、80、443 番ポートを開け、ネームサーバーを登録してから、アプリの `.env` で `MW_DOMAIN` を設定します。[`deploy/powerdns/README.md`](deploy/powerdns/README.md) を参照してください。

---

<a id="code-signing-policy"></a>
## コード署名のポリシー

SignPath Foundation による署名を予定しています。**今のところインストーラーは署名されていません**（[インストーラーとパッケージ](docs/wiki/09-Installers-and-Packaging.md) を参照）。

- **作者:** [Bruno Martin（linckosz）](https://github.com/linckosz)、メンテナー。外部からの貢献はプルリクエストで受け付けています。
- **レビュー担当:** 外部の貢献者からのプルリクエストは、すべて Bruno Martin がレビューします。
- **承認担当:** 署名のリクエストは、すべて Bruno Martin が承認します。
- **プライバシー:** [MoonlightWeb が送るものと、そのオフにし方](https://moonlightweb.top/ja/privacy.html)。

---

<a id="about-the-author"></a>
## 作者について

**15 年以上** の経験を持つ Web 開発者で、長年の **Moonlight** の貢献者です: 主要な Moonlight クライアントすべてに **Video Super Resolution**（リアルタイムの GPU アップスケーリング）を実装し、本家に取り込まれました。Moonlight‑Web は、その低遅延ストリーミングをあらゆるブラウザーに届けます。

| プラットフォーム | 貢献 |
|---|---|
| **Windows（x64 / ARM）、Linux、macOS** | [moonlight‑qt #1557](https://github.com/moonlight-stream/moonlight-qt/pull/1557) |
| **Android** | [moonlight‑android #1567](https://github.com/moonlight-stream/moonlight-android/pull/1567) |
| **iOS と tvOS** | [moonlight‑ios #704](https://github.com/moonlight-stream/moonlight-ios/pull/704) |
| **Xbox** | [moonlight‑xbox #267](https://github.com/TheElixZammuto/moonlight-xbox/pull/267) |

---

<a id="support"></a>
## 支援

MoonlightWeb が役に立ったら、\
コーヒー 1 杯が共有サーバーとドメインの維持の助けになります 🙏

<div align="center">

<a href="https://buymeacoffee.com/brunoocto">
  <img src="https://cdn.buymeacoffee.com/buttons/v2/default-yellow.png" alt="Buy Me A Coffee" height="48">
</a>

</div>

---

<a id="license"></a>
## ライセンス

GNU **GPL‑3.0**。同じライセンスのオープンソースのままにし、**著作権表示を残して原作者をクレジットする** 限り、自由に使用、研究、改変、フォーク、再配布できます。

> Copyright © 2026 Bruno Martin &lt;brunoocto@gmail.com&gt;

サードパーティのコンポーネントのライセンスは [LICENSE](LICENSE) と [COPYRIGHT](COPYRIGHT) を参照してください。

---

<div align="center">

**気に入ったら** ⭐ を付けて、[Discord に参加](https://discord.gg/wfbesPx4UB) 💬、[サーバーにコーヒーを](#support) ☕

</div>
