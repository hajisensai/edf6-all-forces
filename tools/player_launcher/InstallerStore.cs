using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;

internal sealed class Installation {
    public string Version { get; set; }
    public string PackageHash { get; set; }
    public string Folder { get; set; }
    public string ExeHash { get; set; }
    public Dictionary<string,long> Files { get; set; }
}

internal sealed class LauncherSettingsData {
    public string InstallRoot { get; set; }
}

internal static class LauncherConfig {
    internal static string DefaultConfigDir() {
        return Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "EDF6AllForces");
    }
    internal static string DefaultRoot(string configDir) {
        return Path.Combine(configDir, "Launcher");
    }
    private static string SettingsPath(string configDir) {
        return Path.Combine(configDir, "launcher-settings.json");
    }
    internal static string LoadRoot(string configDir) {
        string fallback = DefaultRoot(configDir);
        string path = SettingsPath(configDir);
        if (!File.Exists(path)) return fallback;
        try {
            var data = new JavaScriptSerializer().Deserialize<LauncherSettingsData>(File.ReadAllText(path));
            if (data == null || String.IsNullOrWhiteSpace(data.InstallRoot)) return fallback;
            string full = Path.GetFullPath(data.InstallRoot.Trim());
            return Path.IsPathRooted(full) ? full : fallback;
        } catch (Exception) {
            return fallback;
        }
    }
    internal static void SaveRoot(string configDir, string installRoot) {
        Directory.CreateDirectory(configDir);
        string full = Path.GetFullPath(installRoot.Trim());
        string path = SettingsPath(configDir);
        string next = path + ".new";
        File.WriteAllText(next, new JavaScriptSerializer().Serialize(new LauncherSettingsData { InstallRoot = full }));
        if (File.Exists(path)) File.Replace(next, path, null);
        else File.Move(next, path);
    }
}

internal sealed class InstallerStore {
    private readonly string root;
    internal string Root { get { return root; } }
    private string ChannelFile { get { return Path.Combine(root, "channel.txt"); } }
    private static readonly Regex Device = new Regex(
        @"\A(?:CON|NUL|PRN|AUX|CONIN\$|CONOUT\$|(?:COM|LPT)[0-9¹²³])(?:\.|\z)", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);

    internal InstallerStore(string folder) {
        root = Path.GetFullPath(folder);
        Directory.CreateDirectory(root);
    }
    internal static long AvailableFreeSpace(string folder) {
        try {
            string rootPath = Path.GetPathRoot(Path.GetFullPath(folder));
            if (String.IsNullOrEmpty(rootPath)) return -1;
            return new DriveInfo(rootPath).AvailableFreeSpace;
        } catch (Exception) {
            return -1;
        }
    }
    internal static bool CanUseDirectory(string folder, out string error) {
        error = "";
        try {
            if (String.IsNullOrWhiteSpace(folder)) {
                error = "Directory path is empty.";
                return false;
            }
            string full = Path.GetFullPath(folder.Trim());
            if (!Path.IsPathRooted(full)) {
                error = "Directory path must be absolute.";
                return false;
            }
            Directory.CreateDirectory(full);
            string probe = Path.Combine(full, ".edf6-write-test-" + Guid.NewGuid().ToString("N"));
            File.WriteAllText(probe, "ok");
            File.Delete(probe);
            return true;
        } catch (Exception ex) {
            error = ex.GetBaseException().Message;
            return false;
        }
    }
    private string ActivePath(ReleaseChannel channel) {
        return Path.Combine(root, Release.EffectiveChannel(channel) == ReleaseChannel.Debug ? "active-debug.json" : "active.json");
    }
    internal ReleaseChannel SavedChannel() {
        try {
            if (!File.Exists(ChannelFile)) return ReleaseChannel.Stable;
            string text = File.ReadAllText(ChannelFile).Trim();
            return String.Equals(text, "debug", StringComparison.OrdinalIgnoreCase)
                ? ReleaseChannel.Debug : ReleaseChannel.Stable;
        } catch (IOException) { return ReleaseChannel.Stable; }
    }
    internal void SaveChannel(ReleaseChannel channel) {
        try {
            File.WriteAllText(ChannelFile, channel == ReleaseChannel.Debug ? "debug" : "stable");
        } catch (IOException) { }
    }
    internal static string FileHash(string path) {
        using (var file = File.OpenRead(path))
        using (var sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(file)).Replace("-", "").ToLowerInvariant();
    }
    // ZIP members must be ordinary, distinct Win32 paths strictly below the private staging directory.
    internal static string Member(string folder, string name) {
        var parts = name.Split('/');
        foreach (string part in parts) {
            if (part.Length == 0 || part.EndsWith(".", StringComparison.Ordinal) ||
                    part.EndsWith(" ", StringComparison.Ordinal) || part.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 ||
                    Device.IsMatch(part)) throw new InvalidDataException("Invalid installer ZIP member: " + name);
        }
        return Path.Combine(folder, Path.Combine(parts));
    }
    internal Installation Current() {
        return CurrentForChannel(ReleaseChannel.Stable);
    }
    internal Installation CurrentForChannel(ReleaseChannel channel) {
        string active = ActivePath(channel);
        if (!File.Exists(active)) return null;
        try {
            var info = new JavaScriptSerializer().Deserialize<Installation>(File.ReadAllText(active));
            if (info == null || !Release.IsHash(info.PackageHash) || !Release.IsHash(info.ExeHash) ||
                    info.Files == null || !info.Files.ContainsKey(Release.Installer)) return null;
            string prefix = Release.ReadVersionText(info.Version, channel) + "-";
            Guid id;
            if (info.Folder == null || !info.Folder.StartsWith(prefix, StringComparison.Ordinal) ||
                    !Guid.TryParseExact(info.Folder.Substring(prefix.Length), "N", out id)) return null;
            string folder = Path.Combine(root, info.Folder);
            foreach (var f in info.Files) {
                var saved = new FileInfo(Member(folder, f.Key));
                if (!saved.Exists || saved.Length != f.Value) return null;
            }
            return FileHash(Path.Combine(folder, Release.Installer)) == info.ExeHash ? info : null;
        } catch (IOException) { return null; }
        catch (ArgumentException) { return null; }
        catch (InvalidOperationException) { return null; }
        catch (InvalidDataException) { return null; }
    }
    internal static Dictionary<string,long> Extract(string archive, string folder) {
        var files = new Dictionary<string,long>(StringComparer.OrdinalIgnoreCase);
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        using (var zip = ZipFile.OpenRead(archive)) {
            foreach (var entry in zip.Entries) {
                bool directory = entry.FullName.EndsWith("/", StringComparison.Ordinal);
                string name = directory ? entry.FullName.Substring(0, entry.FullName.Length - 1) : entry.FullName;
                string path = Member(folder, name);
                if (!names.Add(name)) throw new InvalidDataException("Duplicate installer ZIP member: " + name);
                if (directory) { Directory.CreateDirectory(path); continue; }
                Directory.CreateDirectory(Path.GetDirectoryName(path));
                using (var src = entry.Open())
                using (var dst = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None)) {
                    src.CopyTo(dst);
                    if (dst.Length != entry.Length) throw new InvalidDataException("Truncated installer ZIP member: " + name);
                }
                files.Add(name, entry.Length);
            }
        }
        if (!files.ContainsKey(Release.Installer)) throw new InvalidDataException("Installer executable missing.");
        return files;
    }
    internal Installation Install(Release release, Action<long,long> progress, Action extracting) {
        string segments = Path.Combine(root, "downloads");
        string scratch = Path.Combine(root, "staging");
        // The per-user launcher mutex guarantees exclusive access. A closed download keeps its verified segments.
        if (Directory.Exists(scratch)) Directory.Delete(scratch, true);
        Directory.CreateDirectory(scratch);
        string bundle = Path.Combine(scratch, "package.zip");
        string work = Directory.CreateDirectory(Path.Combine(scratch, "unpacked")).FullName;
        try {
            SegmentTransfer.Fetch(release.CloudParts, release.GitZip, release.Size, release.Hash, release.Parts,
                                  segments, bundle, progress);
            extracting();
            string ver = release.VersionText ?? release.Version.ToString();
            var receipt = new Installation { Version = ver, PackageHash = release.Hash,
                Folder = ver + "-" + Guid.NewGuid().ToString("N"), Files = Extract(bundle, work),
                ExeHash = FileHash(Path.Combine(work, Release.Installer)) };
            Directory.Move(work, Path.Combine(root, receipt.Folder));
            // Contract with SegmentTransfer: a hash-named folder contains only this package's temporary downloads.
            string verified = Path.Combine(segments, release.Hash);
            if (Directory.Exists(verified)) Directory.Delete(verified, true);
            return receipt;
        } finally { if (Directory.Exists(scratch)) Directory.Delete(scratch, true); }
    }
    internal void Activate(Installation info) {
        ActivateForChannel(info, ReleaseChannel.Stable);
    }
    internal void ActivateForChannel(Installation info, ReleaseChannel channel) {
        string active = ActivePath(channel);
        string next = active + ".new";
        File.WriteAllText(next, new JavaScriptSerializer().Serialize(info));
        if (File.Exists(active)) File.Replace(next, active, null);
        else File.Move(next, active);
    }
    internal void Start(Installation info) {
        StartForChannel(info, ReleaseChannel.Stable);
    }
    internal void StartForChannel(Installation info, ReleaseChannel channel) {
        string folder = Path.Combine(root, info.Folder);
        var start = new ProcessStartInfo(Path.Combine(folder, Release.Installer)) {
            UseShellExecute = false, WorkingDirectory = folder
        };
        start.EnvironmentVariables["EDF6_SETUP_MANAGED"] = "1";
        start.EnvironmentVariables["EDF6_SETUP_CHANNEL"] = Release.EffectiveChannel(channel) == ReleaseChannel.Debug ? "debug" : "stable";
        start.EnvironmentVariables["EDF6_SETUP_ROOT"] = root;
        string edf41 = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "edf41");
        if (String.IsNullOrEmpty(start.EnvironmentVariables["EDF41_ASSETS"]) && File.Exists(Path.Combine(edf41, "EDF41ASSETS.json")))
            start.EnvironmentVariables["EDF41_ASSETS"] = edf41;
        using (Process child = Process.Start(start)) {
            if (child == null) throw new IOException("Could not start the installer.");
        }
    }
}
