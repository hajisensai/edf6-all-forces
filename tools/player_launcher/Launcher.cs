using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Globalization;
using System.IO;
using System.Net;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

internal sealed class Launcher : Form {
    [DllImport("user32.dll")]
    private static extern bool SetProcessDPIAware();

    // EDF 6 Tactical HUD palette
    private static readonly Color BgCanvas = Color.FromArgb(9, 14, 21);
    private static readonly Color BgHeader = Color.FromArgb(13, 21, 32);
    private static readonly Color BgPanel = Color.FromArgb(15, 24, 36);
    private static readonly Color BgPanelHover = Color.FromArgb(20, 33, 50);
    private static readonly Color BgWell = Color.FromArgb(7, 11, 17);
    private static readonly Color BorderDim = Color.FromArgb(32, 49, 71);
    private static readonly Color BorderMid = Color.FromArgb(48, 74, 106);
    private static readonly Color InkPrimary = Color.FromArgb(234, 242, 250);
    private static readonly Color InkMuted = Color.FromArgb(136, 158, 184);
    private static readonly Color InkDim = Color.FromArgb(88, 110, 136);
    private static readonly Color StableAccent = Color.FromArgb(56, 189, 248);
    private static readonly Color StableGreen = Color.FromArgb(34, 211, 122);
    private static readonly Color DebugAccent = Color.FromArgb(245, 166, 35);
    private static readonly Color DangerColor = Color.FromArgb(239, 68, 68);

    private enum LauncherState {
        Checking,
        ReadyToLaunch,
        UpdateAvailable,
        ReadyToInstall,
        OfflineReady,
        OfflineError,
        Downloading,
        Extracting,
        ActionError
    }

    private readonly string configDir;
    private InstallerStore store;
    private readonly System.Windows.Forms.Timer animTimer = new System.Windows.Forms.Timer();
    private readonly object stateLock = new object();

    private bool zh = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh";
    private ReleaseChannel channel;
    private LauncherState state = LauncherState.Checking;
    private Installation currentInstall;
    private Release latestRelease;
    private string statusText = "";
    private string detailText = "";
    private long downloadedBytes;
    private long totalBytes;
    private int checkGeneration;
    private int sweepTick;
    private float dpiScale = 1f;

    // Interactive regions in client coordinates
    private Rectangle headerRect;
    private Rectangle langBtnRect;
    private Rectangle minBtnRect;
    private Rectangle closeBtnRect;
    private Rectangle stableCardRect;
    private Rectangle debugCardRect;
    private Rectangle storageBarRect;
    private Rectangle openDirBtnRect;
    private Rectangle changeDirBtnRect;
    private Rectangle telemetryRect;
    private Rectangle progressRect;
    private Rectangle manualLinkRect;
    private Rectangle refreshLinkRect;
    private Rectangle secondaryBtnRect;
    private Rectangle primaryBtnRect;

    private string hoveredId = "";
    private bool dragging;
    private Point dragOrigin;

    private string T(string chinese, string english) { return zh ? chinese : english; }

    private Color Accent {
        get { return channel == ReleaseChannel.Debug ? DebugAccent : StableAccent; }
    }

    private bool IsBusy {
        get {
            lock (stateLock) {
                return state == LauncherState.Downloading || state == LauncherState.Extracting;
            }
        }
    }

    internal Launcher() {
        configDir = LauncherConfig.DefaultConfigDir();
        string root = LauncherConfig.LoadRoot(configDir);
        try {
            store = new InstallerStore(root);
        } catch (Exception) {
            store = new InstallerStore(LauncherConfig.DefaultRoot(configDir));
        }
        channel = store.SavedChannel();

        Text = T("EDF6 全军出击 · 启动器", "EDF6 All Forces · Launcher");
        FormBorderStyle = FormBorderStyle.None;
        StartPosition = FormStartPosition.CenterScreen;
        BackColor = BgCanvas;
        DoubleBuffered = true;
        KeyPreview = true;

        using (Graphics g = CreateGraphics()) {
            dpiScale = Math.Max(1f, g.DpiX / 96f);
        }
        ClientSize = new Size(S(660), S(492));
        ComputeLayout();

        animTimer.Interval = 60;
        animTimer.Tick += delegate {
            sweepTick = (sweepTick + 1) % 60;
            Invalidate();
        };

        Shown += delegate {
            animTimer.Start();
            BeginCheck(channel);
        };
        FormClosed += delegate { animTimer.Dispose(); };
    }

    private int S(int px) { return (int)Math.Round(px * dpiScale); }

    private void ComputeLayout() {
        int w = ClientSize.Width;
        int h = ClientSize.Height;
        int pad = S(22);

        headerRect = new Rectangle(0, 0, w, S(58));
        closeBtnRect = new Rectangle(w - S(42), S(12), S(32), S(32));
        minBtnRect = new Rectangle(w - S(78), S(12), S(32), S(32));
        langBtnRect = new Rectangle(w - S(142), S(15), S(56), S(26));

        int cardTop = S(76);
        int cardGap = S(14);
        int cardW = (w - pad * 2 - cardGap) / 2;
        int cardH = S(84);
        stableCardRect = new Rectangle(pad, cardTop, cardW, cardH);
        debugCardRect = new Rectangle(pad + cardW + cardGap, cardTop, cardW, cardH);

        storageBarRect = new Rectangle(pad, cardTop + cardH + S(14), w - pad * 2, S(52));
        int dirBtnH = S(28);
        int dirBtnY = storageBarRect.Y + (storageBarRect.Height - dirBtnH) / 2;
        int changeW = S(86);
        int openW = S(56);
        changeDirBtnRect = new Rectangle(storageBarRect.Right - S(12) - changeW, dirBtnY, changeW, dirBtnH);
        openDirBtnRect = new Rectangle(changeDirBtnRect.Left - S(8) - openW, dirBtnY, openW, dirBtnH);

        telemetryRect = new Rectangle(pad, storageBarRect.Bottom + S(14), w - pad * 2, S(118));
        progressRect = new Rectangle(pad, telemetryRect.Bottom + S(14), w - pad * 2, S(42));

        int footY = h - S(58);
        manualLinkRect = new Rectangle(pad, footY + S(10), S(104), S(28));
        refreshLinkRect = new Rectangle(pad + S(112), footY + S(10), S(86), S(28));

        int primaryW = S(184);
        int secondaryW = S(144);
        primaryBtnRect = new Rectangle(w - pad - primaryW, footY + S(2), primaryW, S(40));
        secondaryBtnRect = new Rectangle(primaryBtnRect.Left - S(10) - secondaryW, footY + S(2), secondaryW, S(40));
    }

    private bool ShowSecondaryButton() {
        lock (stateLock) {
            if (currentInstall == null) return false;
            return state == LauncherState.UpdateAvailable ||
                   state == LauncherState.OfflineError ||
                   state == LauncherState.ActionError;
        }
    }

    private bool PrimaryEnabled() {
        lock (stateLock) {
            return state == LauncherState.ReadyToLaunch ||
                   state == LauncherState.UpdateAvailable ||
                   state == LauncherState.ReadyToInstall ||
                   state == LauncherState.OfflineReady ||
                   state == LauncherState.OfflineError ||
                   state == LauncherState.ActionError;
        }
    }

    private string PrimaryLabel() {
        lock (stateLock) {
            switch (state) {
                case LauncherState.Checking:
                    return T("检查版本中…", "CHECKING…");
                case LauncherState.Downloading:
                    return T("正在下载…", "DOWNLOADING…");
                case LauncherState.Extracting:
                    return T("正在解压…", "EXTRACTING…");
                case LauncherState.ReadyToLaunch:
                case LauncherState.OfflineReady:
                    return T("启动安装器", "LAUNCH SETUP");
                case LauncherState.UpdateAvailable:
                    return channel == ReleaseChannel.Debug
                        ? T("更新并启动测试版", "UPDATE DEBUG")
                        : T("更新并启动", "UPDATE & LAUNCH");
                case LauncherState.ReadyToInstall:
                    return channel == ReleaseChannel.Debug
                        ? T("下载并启动测试版", "INSTALL DEBUG")
                        : T("下载并启动", "DOWNLOAD & LAUNCH");
                default:
                    return T("重试连接", "RETRY");
            }
        }
    }

    private void BeginCheck(ReleaseChannel targetChannel) {
        int gen = Interlocked.Increment(ref checkGeneration);
        lock (stateLock) {
            channel = targetChannel;
            state = LauncherState.Checking;
            currentInstall = null;
            latestRelease = null;
            downloadedBytes = 0;
            totalBytes = 0;
            statusText = targetChannel == ReleaseChannel.Debug
                ? T("正在检查最新测试版（每次提交代码自动更新）…", "Checking latest Debug build (auto-updated on push)…")
                : T("正在检查正式版清单…", "Checking stable release manifest…");
            detailText = "";
        }
        store.SaveChannel(targetChannel);
        InstallerStore activeStore = store;
        Text = T("EDF6 全军出击 · 启动器", "EDF6 All Forces · Launcher");
        Invalidate();

        ThreadPool.QueueUserWorkItem(delegate {
            Installation installed = activeStore.CurrentForChannel(targetChannel);
            Release remote = null;
            Exception error = null;
            try {
                remote = Release.LatestForChannel(Release.ReadManifest, targetChannel);
            } catch (Exception ex) {
                error = ex;
            }
            if (Volatile.Read(ref checkGeneration) != gen) return;
            lock (stateLock) {
                currentInstall = installed;
                latestRelease = remote;
                if (remote != null) {
                    if (installed == null) {
                        state = LauncherState.ReadyToInstall;
                        statusText = targetChannel == ReleaseChannel.Debug
                            ? T("测试版就绪，可下载最新构建。", "Debug channel ready. Download the latest push build.")
                            : T("正式版就绪，可下载并打开安装器。", "Stable release ready to download and launch.");
                        detailText = String.Format(T("安装包大小 {0:N1} MiB · 12 线程分片校验下载",
                            "Package {0:N1} MiB · 12-stream SHA-256 verified transfer"), remote.Size / 1048576.0);
                    } else if (remote.IsUpdateFor(installed)) {
                        state = LauncherState.UpdateAvailable;
                        statusText = targetChannel == ReleaseChannel.Debug
                            ? T("测试版有新构建，建议立即更新。", "New main push build detected. Update recommended.")
                            : T("发现新的正式版，可一键更新并启动。", "A newer stable release is available.");
                        detailText = String.Format(T("更新包大小 {0:N1} MiB · 也可跳过更新启动本地版",
                            "Update size {0:N1} MiB · Or launch your local version"), remote.Size / 1048576.0);
                    } else {
                        state = LauncherState.ReadyToLaunch;
                        statusText = targetChannel == ReleaseChannel.Debug
                            ? T("当前测试版已是最新构建。", "Local Debug build matches the latest main push.")
                            : T("当前正式版已是最新版本。", "Local stable release is up to date.");
                        detailText = T("所有文件校验完整，点击右侧按钮立即启动。", "All local files verified. Ready to launch.");
                    }
                } else {
                    string msg = error != null ? error.GetBaseException().Message : T("未知网络错误", "Unknown network error");
                    if (installed != null) {
                        state = LauncherState.OfflineReady;
                        statusText = T("无法连接更新服务器，可离线启动本地版本。", "Could not reach update server. Local version is ready.");
                        detailText = msg;
                    } else {
                        state = LauncherState.OfflineError;
                        statusText = T("无法获取版本清单，请检查网络或使用手动下载。", "Failed to fetch release manifest. Check network or use manual download.");
                        detailText = msg;
                    }
                }
            }
            SafeInvalidate();
        });
    }

    private void BeginPrimaryAction() {
        LauncherState snapState;
        Release snapRelease;
        Installation snapCurrent;
        ReleaseChannel snapChannel;
        lock (stateLock) {
            snapState = state;
            snapRelease = latestRelease;
            snapCurrent = currentInstall;
            snapChannel = channel;
        }
        if (snapState == LauncherState.OfflineError) {
            BeginCheck(snapChannel);
            return;
        }
        if (snapState == LauncherState.ReadyToLaunch || snapState == LauncherState.OfflineReady) {
            LaunchLocal(snapCurrent, snapChannel);
            return;
        }
        if ((snapState == LauncherState.ReadyToInstall || snapState == LauncherState.UpdateAvailable ||
             snapState == LauncherState.ActionError) && snapRelease != null) {
            BeginDownloadAndLaunch(snapRelease, snapChannel);
            return;
        }
        BeginCheck(snapChannel);
    }

    private void LaunchLocal(Installation target, ReleaseChannel targetChannel) {
        if (target == null) return;
        try {
            store.StartForChannel(target, targetChannel);
            Close();
        } catch (Exception ex) {
            lock (stateLock) {
                state = LauncherState.ActionError;
                statusText = T("启动安装器失败。", "Could not start the installer.");
                detailText = ex.GetBaseException().Message;
            }
            Invalidate();
        }
    }

    private void BeginDownloadAndLaunch(Release release, ReleaseChannel targetChannel) {
        InstallerStore activeStore = store;
        lock (stateLock) {
            state = LauncherState.Downloading;
            downloadedBytes = 0;
            totalBytes = release.Size;
            statusText = T("正在 12 线程分片下载并校验 SHA-256…", "Downloading verified segments (12 streams)…");
            detailText = String.Format("{0} ({1:N1} MiB)", release.VersionText, release.Size / 1048576.0);
        }
        Invalidate();

        ThreadPool.QueueUserWorkItem(delegate {
            try {
                Installation next = activeStore.Install(release, delegate(long done, long total) {
                    lock (stateLock) {
                        downloadedBytes = Math.Max(done, downloadedBytes);
                        totalBytes = total;
                    }
                }, delegate {
                    lock (stateLock) {
                        state = LauncherState.Extracting;
                        statusText = T("校验通过，正在解压安装器与模型资产…", "Verified. Extracting installer and assets…");
                    }
                });
                activeStore.StartForChannel(next, targetChannel);
                try { activeStore.ActivateForChannel(next, targetChannel); }
                catch (IOException) { }
                SafeClose();
            } catch (Exception ex) {
                lock (stateLock) {
                    state = LauncherState.ActionError;
                    statusText = T("下载或解压失败，重新点击可断点续传。", "Transfer failed. Retry will resume verified segments.");
                    detailText = ex.GetBaseException().Message;
                }
                SafeInvalidate();
            }
        });
    }

    private void ChooseInstallDirectory() {
        if (IsBusy) return;
        using (var dialog = new FolderBrowserDialog()) {
            dialog.Description = T("选择 EDF6 全军出击安装包的下载与存放目录",
                "Choose where EDF6 All Forces downloads and stores packages");
            dialog.ShowNewFolderButton = true;
            if (Directory.Exists(store.Root)) dialog.SelectedPath = store.Root;
            if (dialog.ShowDialog(this) != DialogResult.OK) return;
            string picked = Path.GetFullPath(dialog.SelectedPath.Trim());
            string driveRoot = Path.GetPathRoot(picked);
            if (!String.IsNullOrEmpty(driveRoot) &&
                String.Equals(picked.TrimEnd('\\'), driveRoot.TrimEnd('\\'), StringComparison.OrdinalIgnoreCase)) {
                picked = Path.Combine(driveRoot, "EDF6AllForces");
            }
            string err;
            if (!InstallerStore.CanUseDirectory(picked, out err)) {
                MessageBox.Show(this,
                    T("无法写入所选目录：", "Cannot write to the selected folder: ") + err,
                    T("目录不可用", "Folder unavailable"),
                    MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            try {
                LauncherConfig.SaveRoot(configDir, picked);
                store = new InstallerStore(picked);
                BeginCheck(channel);
            } catch (Exception ex) {
                MessageBox.Show(this, ex.GetBaseException().Message,
                    T("更改目录失败", "Could not change folder"),
                    MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        }
    }

    private void OpenInstallDirectory() {
        try {
            Directory.CreateDirectory(store.Root);
            Process.Start("explorer.exe", store.Root);
        } catch (Exception) { }
    }

    private void SafeInvalidate() {
        try {
            if (!IsDisposed && IsHandleCreated) BeginInvoke(new Action(Invalidate));
        } catch (InvalidOperationException) { }
    }

    private void SafeClose() {
        try {
            if (!IsDisposed && IsHandleCreated) BeginInvoke(new Action(Close));
        } catch (InvalidOperationException) { }
    }

    // ------------------------------------------------------------------ Input

    private string HitTest(Point p) {
        if (closeBtnRect.Contains(p)) return "close";
        if (minBtnRect.Contains(p)) return "min";
        if (langBtnRect.Contains(p)) return "lang";
        if (!IsBusy && stableCardRect.Contains(p)) return "stable";
        if (!IsBusy && debugCardRect.Contains(p)) return "debug";
        if (openDirBtnRect.Contains(p)) return "open_dir";
        if (!IsBusy && changeDirBtnRect.Contains(p)) return "change_dir";
        if (manualLinkRect.Contains(p)) return "manual";
        if (!IsBusy && refreshLinkRect.Contains(p)) return "refresh";
        if (PrimaryEnabled() && primaryBtnRect.Contains(p)) return "primary";
        if (!IsBusy && ShowSecondaryButton() && secondaryBtnRect.Contains(p)) return "secondary";
        return "";
    }

    protected override void OnMouseMove(MouseEventArgs e) {
        base.OnMouseMove(e);
        if (dragging) {
            Point cur = PointToScreen(e.Location);
            Location = new Point(cur.X - dragOrigin.X, cur.Y - dragOrigin.Y);
            return;
        }
        string hit = HitTest(e.Location);
        if (hit != hoveredId) {
            hoveredId = hit;
            Cursor = hit.Length > 0 ? Cursors.Hand : Cursors.Default;
            Invalidate();
        }
    }

    protected override void OnMouseLeave(EventArgs e) {
        base.OnMouseLeave(e);
        if (hoveredId.Length > 0) {
            hoveredId = "";
            Cursor = Cursors.Default;
            Invalidate();
        }
    }

    protected override void OnMouseDown(MouseEventArgs e) {
        base.OnMouseDown(e);
        if (e.Button != MouseButtons.Left) return;
        string hit = HitTest(e.Location);
        if (hit.Length == 0 && headerRect.Contains(e.Location)) {
            dragging = true;
            dragOrigin = e.Location;
            return;
        }
        if (hit == "close") {
            if (!IsBusy) Close();
        } else if (hit == "min") {
            WindowState = FormWindowState.Minimized;
        } else if (hit == "lang") {
            zh = !zh;
            Text = T("EDF6 全军出击 · 启动器", "EDF6 All Forces · Launcher");
            if (!IsBusy) BeginCheck(channel);
            else Invalidate();
        } else if (hit == "stable" && channel != ReleaseChannel.Stable) {
            BeginCheck(ReleaseChannel.Stable);
        } else if (hit == "debug" && channel != ReleaseChannel.Debug) {
            BeginCheck(ReleaseChannel.Debug);
        } else if (hit == "open_dir") {
            OpenInstallDirectory();
        } else if (hit == "change_dir") {
            ChooseInstallDirectory();
        } else if (hit == "manual") {
            try { Process.Start(Release.Site + "/download"); } catch (Exception) { }
        } else if (hit == "refresh") {
            BeginCheck(channel);
        } else if (hit == "primary") {
            BeginPrimaryAction();
        } else if (hit == "secondary") {
            Installation snap;
            ReleaseChannel ch;
            lock (stateLock) { snap = currentInstall; ch = channel; }
            LaunchLocal(snap, ch);
        }
    }

    protected override void OnMouseUp(MouseEventArgs e) {
        base.OnMouseUp(e);
        dragging = false;
    }

    protected override void OnKeyDown(KeyEventArgs e) {
        base.OnKeyDown(e);
        if (e.KeyCode == Keys.Escape && !IsBusy) Close();
        else if (e.KeyCode == Keys.Enter && PrimaryEnabled()) BeginPrimaryAction();
    }

    // ------------------------------------------------------------------ Rendering (EDF 6 Tactical HUD)

    protected override void OnPaint(PaintEventArgs e) {
        Graphics g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;

        int w = ClientSize.Width;
        int h = ClientSize.Height;
        Color accent = Accent;

        // 1. Tactical dark background + subtle grid
        using (var bg = new LinearGradientBrush(ClientRectangle, Color.FromArgb(12, 19, 29), BgCanvas, 90f)) {
            g.FillRectangle(bg, ClientRectangle);
        }
        using (var gridPen = new Pen(Color.FromArgb(16, 120, 175, 220), 1f)) {
            int step = S(28);
            for (int x = step; x < w; x += step) g.DrawLine(gridPen, x, headerRect.Bottom, x, h);
            for (int y = headerRect.Bottom + step; y < h; y += step) g.DrawLine(gridPen, 0, y, w, y);
        }

        // 2. Top header bar
        using (var hb = new SolidBrush(BgHeader)) g.FillRectangle(hb, headerRect);
        using (var stripe = new SolidBrush(accent)) g.FillRectangle(stripe, 0, 0, w, S(3));
        using (var hLine = new Pen(BorderDim, 1f)) g.DrawLine(hLine, 0, headerRect.Bottom, w, headerRect.Bottom);

        DrawEdfEmblem(g, new Rectangle(S(20), S(13), S(32), S(32)), accent);
        using (var titleFont = new Font("Microsoft YaHei UI", 12.5f, FontStyle.Bold))
        using (var subFont = new Font("Consolas", 7.8f, FontStyle.Regular))
        using (var tb = new SolidBrush(InkPrimary))
        using (var sb = new SolidBrush(accent)) {
            g.DrawString(T("EDF6 // 全军出击", "EDF6 // ALL FORCES"), titleFont, tb, S(62), S(12));
            g.DrawString(T("地球防卫军 6  ·  战术部署启动器", "EARTH DEFENSE FORCE 6  ·  TACTICAL DEPLOYMENT LAUNCHER"), subFont, sb, S(63), S(35));
        }

        // Header buttons (Lang, Min, Close)
        DrawHeaderButton(g, langBtnRect, zh ? "EN" : "中文", hoveredId == "lang", false, true);
        DrawHeaderButton(g, minBtnRect, "—", hoveredId == "min", false, false);
        DrawHeaderButton(g, closeBtnRect, "×", hoveredId == "close", true, false);

        // 3. Channel Selector Cards
        DrawChannelCard(g, stableCardRect, ReleaseChannel.Stable,
            "01", T("正式版", "STABLE"), T("稳定", "STABLE"),
            T("稳定发布版本 · 推荐日常与联机游玩", "Verified release · Recommended for play"),
            StableAccent, StableGreen, hoveredId == "stable");

        DrawChannelCard(g, debugCardRect, ReleaseChannel.Debug,
            "02", T("测试版", "DEBUG"), T("自动更新", "AUTO-PUSH"),
            T("每次提交代码自动更新 · 最新功能，可能不稳定", "Auto-updated on main push · Latest build"),
            DebugAccent, DebugAccent, hoveredId == "debug");

        // 3b. Storage Location Bar
        DrawStorageBar(g, storageBarRect, accent);

        // 4. Telemetry Status Panel
        DrawTelemetryPanel(g, telemetryRect, accent);

        // 5. Segmented Tactical Progress Gauge
        DrawProgressGauge(g, progressRect, accent);

        // 6. Footer Links & Action Buttons
        DrawFooterLink(g, manualLinkRect, T("手动下载页 ↗", "Manual downloads ↗"), hoveredId == "manual", accent);
        DrawFooterLink(g, refreshLinkRect, T("刷新检查 ↻", "Refresh ↻"), hoveredId == "refresh", accent);

        if (ShowSecondaryButton()) {
            DrawTacticalButton(g, secondaryBtnRect, T("启动本地版", "LAUNCH LOCAL"),
                false, hoveredId == "secondary", !IsBusy, BorderMid);
        }
        DrawTacticalButton(g, primaryBtnRect, PrimaryLabel(),
            true, hoveredId == "primary", PrimaryEnabled(), accent);

        // 7. Outer tactical frame & corner brackets
        using (var framePen = new Pen(BorderDim, 1f)) {
            g.DrawRectangle(framePen, 0, 0, w - 1, h - 1);
        }
        DrawCornerBrackets(g, new Rectangle(2, 2, w - 5, h - 5), S(10), accent);
    }

    private void DrawEdfEmblem(Graphics g, Rectangle r, Color accent) {
        int cx = r.X + r.Width / 2;
        int cy = r.Y + r.Height / 2;
        int rad = r.Width / 2 - S(1);
        PointF[] hex = new PointF[6];
        for (int i = 0; i < 6; i++) {
            double ang = (Math.PI / 3.0) * i - Math.PI / 2.0;
            hex[i] = new PointF(cx + (float)(Math.Cos(ang) * rad), cy + (float)(Math.Sin(ang) * rad));
        }
        using (var fill = new SolidBrush(Color.FromArgb(26, accent)))
        using (var pen = new Pen(accent, 1.6f)) {
            g.FillPolygon(fill, hex);
            g.DrawPolygon(pen, hex);
        }
        // Inner chevron / wings emblem
        PointF[] chevron = new PointF[] {
            new PointF(cx - rad * 0.48f, cy + rad * 0.16f),
            new PointF(cx, cy - rad * 0.46f),
            new PointF(cx + rad * 0.48f, cy + rad * 0.16f),
            new PointF(cx + rad * 0.24f, cy + rad * 0.16f),
            new PointF(cx, cy - rad * 0.14f),
            new PointF(cx - rad * 0.24f, cy + rad * 0.16f)
        };
        using (var cb = new SolidBrush(accent)) g.FillPolygon(cb, chevron);
        using (var bar = new SolidBrush(InkPrimary)) {
            g.FillRectangle(bar, cx - rad * 0.34f, cy + rad * 0.28f, rad * 0.68f, S(2));
        }
    }

    private void DrawHeaderButton(Graphics g, Rectangle r, string text, bool hover, bool danger, bool small) {
        Color bg = hover ? (danger ? Color.FromArgb(180, 48, 48) : Color.FromArgb(30, 46, 68)) : Color.Transparent;
        if (hover) {
            using (var b = new SolidBrush(bg)) g.FillRectangle(b, r);
        }
        if (small) {
            using (var p = new Pen(hover ? Accent : BorderDim, 1f)) g.DrawRectangle(p, r);
        }
        using (var f = new Font(small ? "Microsoft YaHei UI" : "Segoe UI", small ? 8.5f : 11f, FontStyle.Bold))
        using (var br = new SolidBrush(hover ? Color.White : InkMuted))
        using (var sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center }) {
            g.DrawString(text, f, br, r, sf);
        }
    }

    private void DrawChannelCard(Graphics g, Rectangle r, ReleaseChannel cardChannel, string code,
                                 string title, string badge, string desc, Color accent, Color led, bool hover) {
        bool selected = (channel == cardChannel);
        Color bg = selected ? Color.FromArgb(20, 32, 48) : (hover && !IsBusy ? BgPanelHover : BgPanel);
        using (var b = new SolidBrush(bg)) g.FillRectangle(b, r);
        if (selected) {
            using (var glow = new LinearGradientBrush(r, Color.FromArgb(34, accent), Color.FromArgb(4, accent), 0f)) {
                g.FillRectangle(glow, r);
            }
            using (var bar = new SolidBrush(accent)) g.FillRectangle(bar, r.X, r.Y, S(4), r.Height);
        }
        using (var pen = new Pen(selected ? accent : (hover && !IsBusy ? BorderMid : BorderDim), selected ? 1.5f : 1f)) {
            g.DrawRectangle(pen, r);
        }
        if (selected) DrawCornerBrackets(g, r, S(7), accent);

        // LED dot
        int ledSize = S(8);
        using (var lb = new SolidBrush(selected ? led : InkDim)) {
            g.FillEllipse(lb, r.X + S(16), r.Y + S(17), ledSize, ledSize);
        }

        // Code + Title
        using (var codeFont = new Font("Consolas", 8.5f, FontStyle.Bold))
        using (var titleFont = new Font("Microsoft YaHei UI", 11f, FontStyle.Bold))
        using (var descFont = new Font("Microsoft YaHei UI", 8.5f, FontStyle.Regular))
        using (var badgeFont = new Font("Consolas", 7.5f, FontStyle.Bold))
        using (var cb = new SolidBrush(selected ? accent : InkDim))
        using (var tb = new SolidBrush(selected ? InkPrimary : InkMuted))
        using (var db = new SolidBrush(selected ? Color.FromArgb(176, 198, 222) : InkDim)) {
            g.DrawString(code, codeFont, cb, r.X + S(30), r.Y + S(14));
            g.DrawString(title, titleFont, tb, r.X + S(52), r.Y + S(11));

            // Badge pill on top-right
            SizeF bSize = g.MeasureString(badge, badgeFont);
            var badgeRect = new RectangleF(r.Right - bSize.Width - S(20), r.Y + S(12), bSize.Width + S(10), S(18));
            using (var bb = new SolidBrush(Color.FromArgb(selected ? 42 : 20, accent)))
            using (var bp = new Pen(Color.FromArgb(selected ? 190 : 80, accent), 1f))
            using (var sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center }) {
                g.FillRectangle(bb, badgeRect);
                g.DrawRectangle(bp, badgeRect.X, badgeRect.Y, badgeRect.Width, badgeRect.Height);
                g.DrawString(badge, badgeFont, cb, badgeRect, sf);
            }

            var descRect = new RectangleF(r.X + S(16), r.Y + S(44), r.Width - S(28), S(34));
            g.DrawString(desc, descFont, db, descRect);
        }
    }

    private void DrawStorageBar(Graphics g, Rectangle r, Color accent) {
        using (var bg = new SolidBrush(BgPanel)) g.FillRectangle(bg, r);
        using (var pen = new Pen(BorderDim, 1f)) g.DrawRectangle(pen, r);

        string rootPath = store != null ? store.Root : "";
        long freeBytes = InstallerStore.AvailableFreeSpace(rootPath);
        string freeText = "";
        Color freeColor = StableGreen;
        if (freeBytes >= 0) {
            double freeGb = freeBytes / 1073741824.0;
            freeText = String.Format(T("可用 {0:0.0} GB", "{0:0.0} GB free"), freeGb);
            if (freeGb < 3.0) freeColor = DangerColor;
            else if (freeGb < 6.0) freeColor = DebugAccent;
        }

        int textMaxW = Math.Max(S(80), openDirBtnRect.Left - r.X - S(24));
        using (var labelFont = new Font("Microsoft YaHei UI", 7.8f, FontStyle.Bold))
        using (var freeFont = new Font("Consolas", 7.8f, FontStyle.Bold))
        using (var pathFont = new Font("Consolas", 8.6f, FontStyle.Regular))
        using (var lb = new SolidBrush(InkDim))
        using (var fb = new SolidBrush(freeColor))
        using (var pb = new SolidBrush(InkPrimary))
        using (var sfPath = new StringFormat { Trimming = StringTrimming.EllipsisPath, FormatFlags = StringFormatFlags.NoWrap }) {
            string label = T("下载与存放目录", "DOWNLOAD & STORAGE FOLDER");
            g.DrawString(label, labelFont, lb, r.X + S(14), r.Y + S(8));
            if (freeText.Length > 0) {
                SizeF labelSz = g.MeasureString(label, labelFont);
                g.DrawString("·  " + freeText, freeFont, fb, r.X + S(18) + labelSz.Width, r.Y + S(9));
            }
            g.DrawString(rootPath, pathFont, pb, new RectangleF(r.X + S(14), r.Y + S(27), textMaxW, S(18)), sfPath);
        }

        DrawCompactButton(g, openDirBtnRect, T("打开", "OPEN"), hoveredId == "open_dir", true, accent);
        DrawCompactButton(g, changeDirBtnRect, T("更改目录", "CHANGE"), hoveredId == "change_dir", !IsBusy, accent);
    }

    private void DrawCompactButton(Graphics g, Rectangle r, string text, bool hover, bool enabled, Color accent) {
        Color fill = !enabled ? Color.FromArgb(18, 26, 38) : (hover ? BgPanelHover : BgWell);
        Color border = !enabled ? BorderDim : (hover ? accent : BorderMid);
        Color ink = !enabled ? InkDim : (hover ? InkPrimary : InkMuted);
        using (var br = new SolidBrush(fill))
        using (var pen = new Pen(border, 1f)) {
            g.FillRectangle(br, r);
            g.DrawRectangle(pen, r);
        }
        using (var f = new Font("Microsoft YaHei UI", 8.3f, FontStyle.Bold))
        using (var tb = new SolidBrush(ink))
        using (var sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center }) {
            g.DrawString(text, f, tb, r, sf);
        }
    }

    private void DrawTelemetryPanel(Graphics g, Rectangle r, Color accent) {
        LauncherState snapState;
        Installation snapCurrent;
        Release snapRelease;
        string snapStatus;
        string snapDetail;
        lock (stateLock) {
            snapState = state;
            snapCurrent = currentInstall;
            snapRelease = latestRelease;
            snapStatus = statusText;
            snapDetail = detailText;
        }

        using (var bg = new SolidBrush(BgWell)) g.FillRectangle(bg, r);
        using (var pen = new Pen(BorderDim, 1f)) g.DrawRectangle(pen, r);
        DrawCornerBrackets(g, r, S(6), BorderMid);

        int colW = (r.Width - S(32)) / 3;
        int topY = r.Y + S(12);
        string chanLabel = channel == ReleaseChannel.Debug ? T("测试版", "DEBUG (PUSH)") : T("正式版", "STABLE");
        string localVer = snapCurrent != null ? snapCurrent.Version : T("未安装", "NOT INSTALLED");
        string remoteVer = snapRelease != null
            ? snapRelease.VersionText
            : (snapState == LauncherState.Checking ? T("检查中…", "CHECKING…") : T("离线 / 不可用", "OFFLINE"));

        DrawTelemetryCell(g, new Rectangle(r.X + S(16), topY, colW, S(42)), T("当前通道", "CHANNEL"), chanLabel, accent);
        DrawTelemetryCell(g, new Rectangle(r.X + S(16) + colW, topY, colW, S(42)), T("本地版本", "LOCAL BUILD"),
            localVer, snapCurrent != null ? StableGreen : InkMuted);
        DrawTelemetryCell(g, new Rectangle(r.X + S(16) + colW * 2, topY, colW, S(42)), T("云端最新", "REMOTE LATEST"),
            remoteVer, snapRelease != null ? InkPrimary : InkMuted);

        // Divider line
        int divY = r.Y + S(60);
        using (var div = new Pen(Color.FromArgb(24, 38, 56), 1f)) {
            g.DrawLine(div, r.X + S(14), divY, r.Right - S(14), divY);
        }

        // Status + Detail text
        bool isErr = (snapState == LauncherState.OfflineError || snapState == LauncherState.ActionError);
        Color statusColor = isErr ? DangerColor : (snapState == LauncherState.ReadyToLaunch ? StableGreen : InkPrimary);
        using (var stFont = new Font("Microsoft YaHei UI", 9.5f, FontStyle.Bold))
        using (var dtFont = new Font("Microsoft YaHei UI", 8.5f, FontStyle.Regular))
        using (var sb = new SolidBrush(statusColor))
        using (var db = new SolidBrush(isErr ? Color.FromArgb(248, 150, 150) : InkMuted)) {
            g.DrawString(snapStatus, stFont, sb, new RectangleF(r.X + S(16), divY + S(10), r.Width - S(32), S(22)));
            g.DrawString(snapDetail, dtFont, db, new RectangleF(r.X + S(16), divY + S(33), r.Width - S(32), S(22)));
        }
    }

    private void DrawTelemetryCell(Graphics g, Rectangle r, string label, string value, Color valueColor) {
        using (var lf = new Font("Consolas", 7.5f, FontStyle.Regular))
        using (var vf = new Font("Consolas", 9.5f, FontStyle.Bold))
        using (var lb = new SolidBrush(InkDim))
        using (var vb = new SolidBrush(valueColor))
        using (var sf = new StringFormat { Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap }) {
            g.DrawString(label, lf, lb, new RectangleF(r.X, r.Y, r.Width - S(8), S(16)), sf);
            g.DrawString(value, vf, vb, new RectangleF(r.X, r.Y + S(18), r.Width - S(8), S(22)), sf);
        }
    }

    private void DrawProgressGauge(Graphics g, Rectangle r, Color accent) {
        LauncherState snapState;
        long done, total;
        lock (stateLock) {
            snapState = state;
            done = downloadedBytes;
            total = totalBytes;
        }

        int barH = S(16);
        var barRect = new Rectangle(r.X, r.Y + S(20), r.Width, barH);
        using (var bg = new SolidBrush(BgWell)) g.FillRectangle(bg, barRect);
        using (var bp = new Pen(BorderDim, 1f)) g.DrawRectangle(bp, barRect);

        bool indeterminate = (snapState == LauncherState.Checking || snapState == LauncherState.Extracting);
        double ratio = 0.0;
        if (snapState == LauncherState.Downloading && total > 0) {
            ratio = Math.Max(0.0, Math.Min(1.0, (double)done / total));
        } else if (snapState == LauncherState.ReadyToLaunch || snapState == LauncherState.OfflineReady) {
            ratio = 1.0;
        }

        // Top telemetry label above bar
        string leftLabel = T("传输状态", "TRANSFER TELEMETRY");
        string rightLabel;
        if (snapState == LauncherState.Downloading && total > 0) {
            rightLabel = String.Format("{0:0.0}%   {1:N1} / {2:N1} MiB",
                ratio * 100.0, done / 1048576.0, total / 1048576.0);
        } else if (snapState == LauncherState.Extracting) {
            rightLabel = T("解压校验中…", "EXTRACTING…");
        } else if (snapState == LauncherState.Checking) {
            rightLabel = T("同步清单中…", "SYNCING MANIFEST…");
        } else if (snapState == LauncherState.ReadyToLaunch || snapState == LauncherState.OfflineReady) {
            rightLabel = T("就绪 · 100%", "READY // 100%");
        } else {
            rightLabel = T("待命", "STANDBY");
        }

        using (var f = new Font("Consolas", 8.2f, FontStyle.Bold))
        using (var lb = new SolidBrush(InkDim))
        using (var rb = new SolidBrush(indeterminate || snapState == LauncherState.Downloading ? accent : InkMuted))
        using (var sfRight = new StringFormat { Alignment = StringAlignment.Far }) {
            g.DrawString(leftLabel, f, lb, r.X, r.Y);
            g.DrawString(rightLabel, f, rb, new RectangleF(r.X, r.Y, r.Width, S(16)), sfRight);
        }

        // Segmented HUD cells
        int segments = 32;
        int gap = S(3);
        int innerPad = S(3);
        float cellW = (barRect.Width - innerPad * 2 - gap * (segments - 1)) / (float)segments;
        float cellH = barRect.Height - innerPad * 2;
        int litCount = (int)Math.Round(ratio * segments);
        int sweepPos = (sweepTick * segments) / 60;

        for (int i = 0; i < segments; i++) {
            float cx = barRect.X + innerPad + i * (cellW + gap);
            float cy = barRect.Y + innerPad;
            Color fillColor;
            if (indeterminate) {
                int dist = Math.Abs(i - sweepPos);
                if (dist > segments / 2) dist = segments - dist;
                int alpha = dist == 0 ? 240 : (dist == 1 ? 165 : (dist == 2 ? 95 : 22));
                fillColor = Color.FromArgb(alpha, accent);
            } else if (i < litCount) {
                Color c = (snapState == LauncherState.ReadyToLaunch || snapState == LauncherState.OfflineReady)
                    ? StableGreen : accent;
                fillColor = c;
            } else {
                fillColor = Color.FromArgb(20, 32, 48);
            }
            using (var cb = new SolidBrush(fillColor)) {
                g.FillRectangle(cb, cx, cy, Math.Max(1f, cellW), Math.Max(1f, cellH));
            }
        }
    }

    private void DrawFooterLink(Graphics g, Rectangle r, string text, bool hover, Color accent) {
        using (var f = new Font("Microsoft YaHei UI", 8.8f, hover ? FontStyle.Underline : FontStyle.Regular))
        using (var br = new SolidBrush(hover ? accent : InkMuted))
        using (var sf = new StringFormat { Alignment = StringAlignment.Near, LineAlignment = StringAlignment.Center }) {
            g.DrawString(text, f, br, r, sf);
        }
    }

    private void DrawTacticalButton(Graphics g, Rectangle r, string text, bool primary, bool hover, bool enabled, Color accent) {
        int cut = S(8);
        Point[] poly = new Point[] {
            new Point(r.Left + cut, r.Top),
            new Point(r.Right, r.Top),
            new Point(r.Right, r.Bottom - cut),
            new Point(r.Right - cut, r.Bottom),
            new Point(r.Left, r.Bottom),
            new Point(r.Left, r.Top + cut)
        };
        Color fill;
        Color border;
        Color ink;
        if (!enabled) {
            fill = Color.FromArgb(22, 31, 44);
            border = BorderDim;
            ink = InkDim;
        } else if (primary) {
            fill = hover ? ControlPaint.Light(accent, 0.12f) : accent;
            border = ControlPaint.Light(accent, 0.25f);
            ink = Color.FromArgb(8, 14, 22);
        } else {
            fill = hover ? BgPanelHover : BgPanel;
            border = hover ? accent : BorderMid;
            ink = hover ? InkPrimary : InkMuted;
        }
        using (var br = new SolidBrush(fill))
        using (var pen = new Pen(border, 1.4f)) {
            g.FillPolygon(br, poly);
            g.DrawPolygon(pen, poly);
        }
        using (var f = new Font("Microsoft YaHei UI", 9.8f, FontStyle.Bold))
        using (var tb = new SolidBrush(ink))
        using (var sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center }) {
            g.DrawString(text, f, tb, r, sf);
        }
    }

    private static void DrawCornerBrackets(Graphics g, Rectangle r, int len, Color color) {
        using (var p = new Pen(color, 1.5f)) {
            // Top-left
            g.DrawLine(p, r.Left, r.Top, r.Left + len, r.Top);
            g.DrawLine(p, r.Left, r.Top, r.Left, r.Top + len);
            // Top-right
            g.DrawLine(p, r.Right - len, r.Top, r.Right, r.Top);
            g.DrawLine(p, r.Right, r.Top, r.Right, r.Top + len);
            // Bottom-left
            g.DrawLine(p, r.Left, r.Bottom, r.Left + len, r.Bottom);
            g.DrawLine(p, r.Left, r.Bottom - len, r.Left, r.Bottom);
            // Bottom-right
            g.DrawLine(p, r.Right - len, r.Bottom, r.Right, r.Bottom);
            g.DrawLine(p, r.Right, r.Bottom - len, r.Right, r.Bottom);
        }
    }

    [STAThread]
    private static void Main() {
        try { SetProcessDPIAware(); } catch (Exception) { }
        ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        using (var mutex = new Mutex(false, @"Local\EDF6AllForces-OnlineSetup")) {
            bool entered;
            try { entered = mutex.WaitOne(0); }
            catch (AbandonedMutexException) { entered = true; }
            if (!entered) {
                MessageBox.Show(CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh"
                    ? "EDF6 全军出击安装器已经在运行。" : "EDF6 All Forces Setup is already running.", "EDF6 All Forces");
                return;
            }
            try { Application.Run(new Launcher()); }
            finally { mutex.ReleaseMutex(); }
        }
    }
}
