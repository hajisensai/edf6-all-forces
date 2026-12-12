using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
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

// The release ZIP's .edf6-index.json (pylib/release_index.py): every file with its SHA-256, data offset in the ZIP
// and content-defined chunks. Each installed version folder keeps the copy it was built from.
internal sealed class IndexChunk {
    public long length { get; set; }
    public string sha256 { get; set; }
}

internal sealed class IndexMember {
    public string name { get; set; }
    public long size { get; set; }
    public string sha256 { get; set; }
    public long offset { get; set; }
    public List<IndexChunk> chunks { get; set; }
}

internal sealed class PackageIndex {
    internal const string FileName = ".edf6-index.json";
    public List<IndexMember> members { get; set; }

    // Checked against the ZIP of zipSize bytes: names install below a folder, no duplicates, chunks add up.
    internal static PackageIndex Parse(byte[] raw, long zipSize) {
        PackageIndex index;
        try {
            string text = new UTF8Encoding(false, true).GetString(raw);
            var json = new JavaScriptSerializer { MaxJsonLength = (int)Release.MaxIndexSize * 2 };
            index = json.Deserialize<PackageIndex>(text);
        } catch (ArgumentException e) { throw new InvalidDataException("Invalid package index.", e); }
        catch (InvalidOperationException e) { throw new InvalidDataException("Invalid package index.", e); }
        if (index == null || index.members == null || index.members.Count == 0)
            throw new InvalidDataException("Invalid package index.");
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (IndexMember m in index.members) {
            if (m == null || m.name == null || m.chunks == null || !Release.IsHash(m.sha256) || m.size < 0 ||
                    m.offset < 0 || m.size > zipSize - m.offset)
                throw new InvalidDataException("Invalid package index member.");
            InstallerStore.Member(@"C:\index", m.name);
            if (String.Equals(m.name, FileName, StringComparison.OrdinalIgnoreCase) || !names.Add(m.name))
                throw new InvalidDataException("Duplicate package index member: " + m.name);
            long sum = 0;
            foreach (IndexChunk c in m.chunks) {
                if (c == null || c.length <= 0 || c.length > SegmentTransfer.MaxChunk || !Release.IsHash(c.sha256))
                    throw new InvalidDataException("Invalid chunk in " + m.name);
                sum += c.length;
            }
            if (sum != m.size) throw new InvalidDataException("Chunks do not cover " + m.name);
        }
        if (!index.members.Exists(delegate(IndexMember m) { return m.name == Release.Installer; }))
            throw new InvalidDataException("Installer executable missing.");
        return index;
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
    private string Downloads { get { return Path.Combine(root, "downloads"); } }
    private string ChunkCache { get { return Path.Combine(Downloads, "chunks"); } }
    private string Staging { get { return Path.Combine(root, "staging"); } }
    private static readonly Regex VersionFolder = new Regex(
        @"\A\d+\.\d+\.\d+(?:-build\.[0-9a-f]{7,40})?-[0-9a-f]{32}\z", RegexOptions.CultureInvariant);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool CreateHardLink(string fileName, string existingFileName, IntPtr securityAttributes);

    // Byte 0 of downloads/lock, exclusively: the same lock tools/installer_update.py takes with msvcrt.locking.
    // Re-entrant within this store, so the launcher holds it from install through start and activation to cleanup:
    // released in between, another updater's cleanup would see the new, not yet active folder as unused.
    private FileStream heldLock;
    private int holdDepth;
    private readonly object holdGate = new object();
    private sealed class Hold : IDisposable {
        private InstallerStore store;
        internal Hold(InstallerStore owner) { store = owner; }
        public void Dispose() { if (store != null) { store.Leave(); store = null; } }
    }
    private void Leave() {
        lock (holdGate) {
            if (--holdDepth == 0) { heldLock.Dispose(); heldLock = null; }
        }
    }
    private IDisposable TryLock() {
        lock (holdGate) {
            if (holdDepth == 0) {
                Directory.CreateDirectory(Downloads);
                var file = new FileStream(Path.Combine(Downloads, "lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.ReadWrite);
                try { file.Lock(0, 1); }
                catch (IOException) { file.Dispose(); return null; }
                heldLock = file;
            }
            ++holdDepth;
            return new Hold(this);
        }
    }
    internal IDisposable LockDownloads() {
        IDisposable held = TryLock();
        if (held == null) throw new IOException("另一个安装器正在下载更新 / Another installer is downloading an update.");
        return held;
    }

    // The Folder of active.json / active-debug.json when it names a version folder of this root; null when an active
    // file exists but cannot be read (cleanup then waits: it cannot tell which folder that channel still uses).
    private HashSet<string> ActiveFolders() {
        var folders = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (string name in new[] { "active.json", "active-debug.json" }) {
            string path = Path.Combine(root, name);
            try {
                if (!File.Exists(path)) continue;
                var info = new JavaScriptSerializer().Deserialize<Installation>(File.ReadAllText(path));
                if (info == null || info.Folder == null) return null;
                if (VersionFolder.IsMatch(info.Folder)) folders.Add(info.Folder);
            } catch (IOException) { return null; }
            catch (UnauthorizedAccessException) { return null; }
            catch (ArgumentException) { return null; }
            catch (InvalidOperationException) { return null; }
        }
        return folders;
    }

    private sealed class LocalChunk {
        internal string Path;
        internal long Offset;
    }

    // What the installed folders hold, by SHA-256, according to their own .edf6-index.json.
    // Nothing here is trusted: every use reads the bytes and checks them first.
    private sealed class LocalSources {
        internal readonly Dictionary<string,List<string>> Files = new Dictionary<string,List<string>>(StringComparer.Ordinal);
        internal readonly Dictionary<string,List<LocalChunk>> Chunks = new Dictionary<string,List<LocalChunk>>(StringComparer.Ordinal);
        private readonly Dictionary<string,string> fileHashes = new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase);

        internal void Add(string folder, PackageIndex index) {
            foreach (IndexMember m in index.members) {
                string path = Member(folder, m.name);
                List<string> paths;
                if (!Files.TryGetValue(m.sha256, out paths)) Files.Add(m.sha256, paths = new List<string>());
                paths.Add(path);
                long at = 0;
                foreach (IndexChunk c in m.chunks) {
                    List<LocalChunk> list;
                    if (!Chunks.TryGetValue(c.sha256, out list)) Chunks.Add(c.sha256, list = new List<LocalChunk>());
                    list.Add(new LocalChunk { Path = path, Offset = at });
                    at += c.length;
                }
            }
        }

        // A local file whose whole content currently has this SHA-256 and size.
        internal string WholeFile(IndexMember m) {
            List<string> paths;
            if (!Files.TryGetValue(m.sha256, out paths)) return null;
            foreach (string path in paths) {
                try {
                    var info = new FileInfo(path);
                    if (!info.Exists || info.Length != m.size) continue;
                    string hash;
                    if (!fileHashes.TryGetValue(path, out hash)) fileHashes.Add(path, hash = FileHash(path));
                    if (hash == m.sha256) return path;
                } catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
            return null;
        }

        // The chunk's bytes from a local file, checked; null when no local copy matches.
        internal byte[] Read(DownloadPart chunk) {
            List<LocalChunk> list;
            if (!Chunks.TryGetValue(chunk.Sha256, out list)) return null;
            var data = new byte[chunk.Length];
            foreach (LocalChunk at in list) {
                try {
                    using (var file = new FileStream(at.Path, FileMode.Open, FileAccess.Read, FileShare.Read)) {
                        if (file.Length < at.Offset + chunk.Length) continue;
                        file.Position = at.Offset;
                        int got = 0;
                        while (got < data.Length) {
                            int n = file.Read(data, got, data.Length - got);
                            if (n == 0) break;
                            got += n;
                        }
                        if (got == data.Length && SegmentTransfer.Digest(data, data.Length) == chunk.Sha256) return data;
                    }
                } catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
            return null;
        }
    }

    private LocalSources FindLocalSources() {
        var sources = new LocalSources();
        foreach (string name in ActiveFolders() ?? new HashSet<string>()) {
            string folder = Path.Combine(root, name);
            string indexPath = Path.Combine(folder, PackageIndex.FileName);
            PackageIndex index;
            try {
                if (!File.Exists(indexPath)) continue;
                byte[] raw = File.ReadAllBytes(indexPath);
                if (raw.LongLength > Release.MaxIndexSize) continue;
                index = PackageIndex.Parse(raw, long.MaxValue);
            } catch (IOException) { continue; }
            catch (UnauthorizedAccessException) { continue; }
            catch (InvalidDataException) { continue; }
            sources.Add(folder, index);
        }
        return sources;
    }

    private static void WriteChunk(Stream dst, ICryptoTransform whole, byte[] data, int count) {
        whole.TransformBlock(data, 0, count, null, 0);
        dst.Write(data, 0, count);
    }

    // A file of the new version, from the chunk cache or a checked local chunk, hashed as it is written.
    private void Assemble(IndexMember m, List<DownloadPart> chunks, string path, LocalSources local) {
        using (var dst = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None))
        using (SHA256 sha = SHA256.Create()) {
            foreach (DownloadPart c in chunks) {
                byte[] data = SegmentTransfer.ReadCached(ChunkCache, c) ?? local.Read(c);
                if (data == null) throw new InvalidDataException("Chunk " + c.Sha256 + " of " + m.name + " is unavailable.");
                WriteChunk(dst, sha, data, (int)c.Length);
            }
            sha.TransformFinalBlock(new byte[0], 0, 0);
            if (dst.Length != m.size || SegmentTransfer.Hex(sha.Hash) != m.sha256)
                throw new InvalidDataException("SHA-256 mismatch: " + m.name);
        }
    }

    // A local file already verified to hold this member: a hard link, or a checked copy when linking fails.
    private static void Reuse(IndexMember m, string source, string path) {
        if (CreateHardLink(path, source, IntPtr.Zero)) return;
        using (var src = new FileStream(source, FileMode.Open, FileAccess.Read, FileShare.Read))
        using (var dst = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None))
        using (SHA256 sha = SHA256.Create()) {
            byte[] buffer = new byte[1 << 20];
            int n;
            while ((n = src.Read(buffer, 0, buffer.Length)) != 0) WriteChunk(dst, sha, buffer, n);
            sha.TransformFinalBlock(new byte[0], 0, 0);
            if (dst.Length != m.size || SegmentTransfer.Hex(sha.Hash) != m.sha256)
                throw new InvalidDataException("SHA-256 mismatch: " + m.name);
        }
    }

    internal Installation Install(Release release, Action<long,long> progress, Action assembling) {
        return InstallFrom(release, release.CloudFile, release.GitZip, progress, assembling);
    }

    // Builds the release in a new version folder, downloading only the chunks neither the cache nor an installed
    // folder holds. progress(done, total) counts the bytes that must be downloaded. Throws unless every file matches
    // the index; the caller activates the returned receipt.
    internal Installation InstallFrom(Release release, string cloudUrl, string gitUrl, Action<long,long> progress, Action assembling) {
        using (LockDownloads()) {
            string cache = ChunkCache;
            Directory.CreateDirectory(cache);
            byte[] raw = SegmentTransfer.ReadCached(cache, release.Index);
            if (raw == null) {
                SegmentTransfer.Fetch(cloudUrl, gitUrl, release.Size, release.Parts, new[] { release.Index }, cache, null);
                raw = SegmentTransfer.ReadCached(cache, release.Index);
                if (raw == null) throw new InvalidDataException("Package index unavailable.");
            }
            PackageIndex index = PackageIndex.Parse(raw, release.Size);

            LocalSources local = FindLocalSources();
            var reuse = new Dictionary<string,string>(StringComparer.Ordinal);
            var fileChunks = new Dictionary<string,List<DownloadPart>>(StringComparer.Ordinal);
            var missing = new Dictionary<string,DownloadPart>(StringComparer.Ordinal);
            var available = new HashSet<string>(StringComparer.Ordinal);
            foreach (IndexMember m in index.members) {
                string whole = local.WholeFile(m);
                if (whole != null) { reuse.Add(m.name, whole); continue; }
                var chunks = new List<DownloadPart>(m.chunks.Count);
                long at = m.offset;
                foreach (IndexChunk c in m.chunks) {
                    var part = new DownloadPart { Offset = at, Length = c.length, Sha256 = c.sha256 };
                    at += c.length;
                    chunks.Add(part);
                    if (available.Contains(c.sha256) || missing.ContainsKey(c.sha256)) continue;
                    if (SegmentTransfer.ReadCached(cache, part) != null || local.Read(part) != null) available.Add(c.sha256);
                    else missing.Add(c.sha256, part);
                }
                fileChunks.Add(m.name, chunks);
            }
            SegmentTransfer.Fetch(cloudUrl, gitUrl, release.Size, release.Parts, new List<DownloadPart>(missing.Values),
                                  cache, progress);
            if (assembling != null) assembling();

            string scratch = Staging;
            if (Directory.Exists(scratch)) Directory.Delete(scratch, true);
            string work = Directory.CreateDirectory(Path.Combine(scratch, "unpacked")).FullName;
            try {
                var files = new Dictionary<string,long>(StringComparer.OrdinalIgnoreCase);
                string exeHash = null;
                foreach (IndexMember m in index.members) {
                    string path = Member(work, m.name);
                    Directory.CreateDirectory(Path.GetDirectoryName(path));
                    string source;
                    if (reuse.TryGetValue(m.name, out source)) Reuse(m, source, path);
                    else Assemble(m, fileChunks[m.name], path, local);
                    files.Add(m.name, m.size);
                    if (m.name == Release.Installer) exeHash = m.sha256;
                }
                File.WriteAllBytes(Path.Combine(work, PackageIndex.FileName), raw);
                files.Add(PackageIndex.FileName, raw.LongLength);
                string ver = release.VersionText ?? release.Version.ToString();
                var receipt = new Installation { Version = ver, PackageHash = release.Hash,
                    Folder = ver + "-" + Guid.NewGuid().ToString("N"), Files = files, ExeHash = exeHash };
                Directory.Move(work, Path.Combine(root, receipt.Folder));
                return receipt;
            } finally { if (Directory.Exists(scratch)) Directory.Delete(scratch, true); }
        }
    }

    // Cleanup runs after the new installer is already started and active: a log line that cannot be written has
    // nowhere else to go, and must not turn that success into an error screen (tools/installer_update.py _log alike).
    private void Log(string subject, Exception error) {
        try {
            File.AppendAllText(Path.Combine(root, "launcher.log"), String.Format(CultureInfo.InvariantCulture,
                "{0:yyyy-MM-dd HH:mm:ss} prune {1}: {2}{3}", DateTime.Now, subject, error.GetBaseException().Message,
                Environment.NewLine));
        } catch (IOException) { }
        catch (UnauthorizedAccessException) { }
    }

    // An installer still running from the folder keeps its EXE / DLLs open; renaming the folder would not notice.
    private static Exception InUse(string folder) {
        foreach (string pattern in new[] { "*.exe", "*.dll" }) {
            foreach (string path in Directory.EnumerateFiles(folder, pattern, SearchOption.AllDirectories)) {
                try {
                    using (new FileStream(path, FileMode.Open, FileAccess.ReadWrite, FileShare.None)) { }
                } catch (IOException e) { return e; }
                catch (UnauthorizedAccessException e) { return e; }
            }
        }
        return null;
    }

    private void Delete(string path) {
        try { Directory.Delete(path, true); }
        catch (IOException e) { Log(path, e); }
        catch (UnauthorizedAccessException e) { Log(path, e); }
    }

    // Removes version folders neither active file names, plus the download cache and staging. A folder in use is
    // left for a later call; so is anything that fails to delete (one line in launcher.log each).
    internal void Prune() {
        using (IDisposable held = TryLock()) {
            if (held == null) return;
            HashSet<string> keep = ActiveFolders();
            if (keep == null) { Log("active.json / active-debug.json", new InvalidDataException("unreadable, cleanup skipped")); return; }
            foreach (string dir in Directory.GetDirectories(root)) {
                string name = Path.GetFileName(dir);
                if (name.EndsWith(".delete", StringComparison.Ordinal) &&
                        VersionFolder.IsMatch(name.Substring(0, name.Length - ".delete".Length))) {
                    Delete(dir);
                    continue;
                }
                if (!VersionFolder.IsMatch(name) || keep.Contains(name)) continue;
                Exception busy;
                try { busy = InUse(dir); }
                catch (IOException e) { busy = e; }
                catch (UnauthorizedAccessException e) { busy = e; }
                if (busy != null) { Log(dir, busy); continue; }
                string doomed = dir + ".delete";
                try {
                    if (Directory.Exists(doomed)) Directory.Delete(doomed, true);
                    Directory.Move(dir, doomed);
                } catch (IOException e) { Log(dir, e); continue; }
                catch (UnauthorizedAccessException e) { Log(dir, e); continue; }
                Delete(doomed);
            }
            foreach (string dir in Directory.GetDirectories(Downloads)) Delete(dir);
            foreach (string file in Directory.GetFiles(Downloads)) {
                if (String.Equals(Path.GetFileName(file), "lock", StringComparison.OrdinalIgnoreCase)) continue;
                try { File.Delete(file); }
                catch (IOException e) { Log(file, e); }
                catch (UnauthorizedAccessException e) { Log(file, e); }
            }
            if (Directory.Exists(Staging)) Delete(Staging);
        }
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
        // The installer updates the exact copy that launched it. Never use the process working directory.
        string setup = typeof(InstallerStore).Assembly.Location;
        start.EnvironmentVariables["EDF6_SETUP_PATH"] = setup;
        start.EnvironmentVariables["EDF6_SETUP_HASH"] = FileHash(setup);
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
