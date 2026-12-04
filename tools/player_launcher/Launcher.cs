using System;
using System.Diagnostics;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.Net;
using System.Threading;
using System.Windows.Forms;

internal sealed class Launcher : Form {
    private readonly bool zh = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh";
    private readonly Label message = new Label();
    private readonly ProgressBar bar = new ProgressBar();
    private readonly System.Windows.Forms.Timer refresh = new System.Windows.Forms.Timer();
    private readonly object progressLock = new object();
    private string status;
    private long downloaded, totalBytes;
    private string T(string chinese, string english) { return zh ? chinese : english; }

    internal Launcher() {
        Text = T("EDF 全军出击安装器", "EDF All Forces Setup");
        StartPosition = FormStartPosition.CenterScreen;
        AutoScaleMode = AutoScaleMode.Dpi;
        Font = SystemFonts.MessageBoxFont;
        ClientSize = new Size(430, 116);
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        message.SetBounds(16, 14, 398, 32);
        bar.SetBounds(16, 50, 398, 18);
        var manual = new LinkLabel { Text = T("手动下载", "Manual downloads"), AutoSize = true, Left = 16, Top = 84 };
        manual.LinkClicked += delegate { Process.Start(Release.Site + "/download"); };
        Controls.AddRange(new Control[] {message, bar, manual});
        status = T("正在检查正式版…", "Checking for a stable release…");
        refresh.Interval = 150;
        refresh.Tick += delegate {
            lock (progressLock) {
                message.Text = totalBytes == 0 ? status : String.Format("{0}   {1:N0} / {2:N0} MiB",
                    status, downloaded / 1048576.0, totalBytes / 1048576.0);
                if (totalBytes == 0) bar.Style = ProgressBarStyle.Marquee;
                else {
                    bar.Style = ProgressBarStyle.Continuous;
                    bar.Value = (int)Math.Min(100, 100.0 * downloaded / totalBytes);
                }
            }
        };
        Shown += delegate { refresh.Start(); ThreadPool.QueueUserWorkItem(delegate { Run(); }); };
        FormClosed += delegate { refresh.Dispose(); };
    }
    private void Status(string value) {
        lock (progressLock) { status = value; downloaded = totalBytes = 0; }
    }
    private void Progress(long done, long total) {
        lock (progressLock) { downloaded = Math.Max(done, downloaded); totalBytes = total; }
    }
    private DialogResult Ask(string text, MessageBoxButtons buttons) {
        try {
            return (DialogResult)Invoke(new Func<DialogResult>(delegate {
                return MessageBox.Show(this, text, Text, buttons, MessageBoxIcon.Information);
            }));
        } catch (InvalidOperationException) {
            if (!IsDisposed && IsHandleCreated) throw;
            return DialogResult.Cancel;
        }
    }
    private void Run() {
        try {
            string root = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                                       "EDF6AllForces", "Launcher");
            var store = new InstallerStore(root);
            Installation current = store.Current();
            Release latest = null;
            try { latest = Release.Latest(Release.ReadManifest); }
            catch (AggregateException error) {
                if (current == null) throw;
                if (Ask(T("无法检查更新。打开已安装的版本 ", "Could not check for updates. Open installed version ")
                        + current.Version + "?\n\n" + error.GetBaseException().Message,
                        MessageBoxButtons.YesNo) != DialogResult.Yes) return;
            }
            if (latest != null && (current == null || latest.Version > Release.ReadVersion(current.Version))) {
                string prompt = current == null
                    ? T("下载并打开正式版 ", "Download and open stable release ")
                    : T("发现新版本，是否更新到 ", "An update is available. Update to ");
                prompt += latest.Version + String.Format(" ({0:N0} MiB)?", latest.Size / 1048576.0);
                if (Ask(prompt, MessageBoxButtons.YesNo) == DialogResult.Yes) {
                    Installation next;
                    try {
                        Status(T("正在分片下载", "Downloading segments"));
                        next = store.Install(latest, Progress, delegate {
                            Status(T("正在解压安装器和模型…", "Extracting the installer and models…"));
                        });
                        store.Start(next);
                    } catch (Exception error) {
                        if (current == null) throw;
                        if (Ask(T("更新失败，是否打开现有版本？", "Update failed. Open the installed version?")
                                + "\n\n" + error.GetBaseException().Message, MessageBoxButtons.YesNo) != DialogResult.Yes) return;
                        store.Start(current);
                        return;
                    }
                    try { store.Activate(next); }
                    catch (IOException error) {
                        Ask(T("安装器已打开，本次版本记录未保存。", "Setup opened, but the installed version could not be saved.")
                            + "\n\n" + error.Message, MessageBoxButtons.OK);
                    }
                    return;
                }
            }
            if (current != null) store.Start(current);
        } catch (Exception error) {
            if (!IsDisposed && IsHandleCreated)
                Ask(T("无法启动安装器。重新打开此 EXE 可继续下载。", "Setup could not start. Reopen this EXE to resume.")
                    + "\n\n" + error.GetBaseException().Message, MessageBoxButtons.OK);
        } finally {
            try { if (!IsDisposed && IsHandleCreated) BeginInvoke(new Action(Close)); }
            catch (InvalidOperationException) { if (!IsDisposed && IsHandleCreated) throw; }
        }
    }
    [STAThread]
    private static void Main() {
        ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        using (var mutex = new Mutex(false, @"Local\EDF6AllForces-OnlineSetup")) {
            bool entered;
            try { entered = mutex.WaitOne(0); }
            catch (AbandonedMutexException) { entered = true; }
            if (!entered) {
                MessageBox.Show(CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh"
                    ? "安装器已经在运行。" : "Setup is already running.", "EDF All Forces");
                return;
            }
            try { Application.Run(new Launcher()); }
            finally { mutex.ReleaseMutex(); }
        }
    }
}
