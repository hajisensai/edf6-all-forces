using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;
using System.Web.Script.Serialization;

internal enum ReleaseChannel {
    Stable = 0,
    Debug = 1
}

internal sealed class Release {
    internal const string Site = "https://edf6.fushi.moe";
    internal const string GitHub = "https://github.com/hajisensai/edf6-all-forces/releases";
    internal const string CloudManifest = Site + "/share/installer/manifest.json";
    internal const string GitManifest = GitHub + "/latest/download/EDF6AllForces-manifest.json";
    internal const string DebugCloudManifest = Site + "/share/installer-debug/manifest.json";
    internal const string DebugGitManifest = GitHub + "/download/nightly/EDF6AllForces-manifest.json";
    internal const string Installer = "EDF6VehicleCrew安装器.exe";
    // Temporarily unify Stable and Debug channels to the same latest Debug build.
    // Flip to false when separating Stable and Debug releases again.
    internal static readonly bool UnifyStableToDebug = true;
    internal static ReleaseChannel EffectiveChannel(ReleaseChannel channel) {
        return UnifyStableToDebug ? ReleaseChannel.Debug : channel;
    }
    private static readonly Regex DebugVersionPattern = new Regex(
        @"\A((?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2})-build\.[0-9a-f]{7,40}\z",
        RegexOptions.CultureInvariant);

    internal ReleaseChannel Channel;
    internal Version Version;
    internal string VersionText;
    internal long Size;
    internal string Hash;
    internal List<DownloadPart> Parts;
    // Where the ZIP's .edf6-index.json member sits (pylib/release_index.py): the file list with per-chunk SHA-256s.
    internal DownloadPart Index;
    internal const long MaxIndexSize = 4L << 20;

    // The whole release ZIP on Cloudflare; it answers byte ranges across its stored pieces.
    internal string CloudFile {
        get {
            string slot = Channel == ReleaseChannel.Debug ? "installer-debug" : "installer";
            return Site + "/share/" + slot + "/" + VersionText + "/0/file";
        }
    }
    internal string GitZip {
        get {
            string tag = Channel == ReleaseChannel.Debug ? "nightly" : "v" + VersionText;
            return GitHub + "/download/" + tag + "/EDF6VehicleCrew-" + VersionText + ".zip";
        }
    }

    private sealed class FileEntry {
        public string name { get; set; }
        public string sha256 { get; set; }
        public long size_bytes { get; set; }
        public List<PartEntry> parts { get; set; }
    }
    private sealed class PartEntry {
        public string name { get; set; }
        public string sha256 { get; set; }
        public long offset { get; set; }
        public long length { get; set; }
    }
    private sealed class IndexEntry {
        public long offset { get; set; }
        public long size { get; set; }
        public string sha256 { get; set; }
    }
    private sealed class Manifest {
        public string slot { get; set; }
        public IndexEntry index { get; set; }
        public string version { get; set; }
        public List<FileEntry> files { get; set; }
    }
    internal static bool IsHash(string s) {
        return s != null && Regex.IsMatch(s, @"\A[0-9a-f]{64}\z", RegexOptions.CultureInvariant);
    }
    internal static Version ReadVersion(string s) {
        Version result;
        if (s == null || !Version.TryParse(s, out result) || result.Build < 0 || result.Revision >= 0 ||
                result.ToString() != s) throw new InvalidDataException("Invalid release version.");
        return result;
    }
    internal static string ReadVersionText(string s, ReleaseChannel channel) {
        channel = EffectiveChannel(channel);
        if (channel == ReleaseChannel.Stable) {
            ReadVersion(s);
            return s;
        }
        if (s == null || !DebugVersionPattern.IsMatch(s))
            throw new InvalidDataException("Invalid debug release version.");
        return s;
    }
    private static Version BaseVersion(string s, ReleaseChannel channel) {
        channel = EffectiveChannel(channel);
        if (channel == ReleaseChannel.Stable) return ReadVersion(s);
        Match m = DebugVersionPattern.Match(s ?? "");
        if (!m.Success) throw new InvalidDataException("Invalid debug release version.");
        return ReadVersion(m.Groups[1].Value);
    }
    internal bool IsUpdateFor(Installation current) {
        if (current == null) return true;
        if (Channel == ReleaseChannel.Debug) {
            return !String.Equals(current.PackageHash, Hash, StringComparison.OrdinalIgnoreCase) ||
                   !String.Equals(current.Version, VersionText, StringComparison.Ordinal);
        }
        return Version > ReadVersion(current.Version);
    }
    internal static Release Parse(string json) {
        return ParseForChannel(json, ReleaseChannel.Stable);
    }
    internal static Release ParseForChannel(string json, ReleaseChannel channel) {
        channel = EffectiveChannel(channel);
        string expectedSlot = channel == ReleaseChannel.Debug ? "installer-debug" : "installer";
        Manifest manifest = new JavaScriptSerializer().Deserialize<Manifest>(json);
        if (manifest == null || manifest.slot != expectedSlot || manifest.files == null || manifest.files.Count == 0)
            throw new InvalidDataException("Invalid installer manifest.");
        string versionText = ReadVersionText(manifest.version, channel);
        Version version = BaseVersion(versionText, channel);
        FileEntry file = manifest.files[0];
        if (file == null || file.name != "EDF6VehicleCrew-" + versionText + ".zip" || !IsHash(file.sha256) ||
                file.size_bytes <= 0 || file.parts == null || file.parts.Count == 0 || file.parts.Count > 999)
            throw new InvalidDataException("Invalid installer package.");
        var parts = new List<DownloadPart>(file.parts.Count);
        long offset = 0;
        foreach (PartEntry p in file.parts) {
            if (p == null || p.name != "part-" + parts.Count.ToString("D3", CultureInfo.InvariantCulture) ||
                    p.offset != offset || p.length <= 0 || p.length > file.size_bytes - offset || !IsHash(p.sha256))
                throw new InvalidDataException("Invalid installer package segment.");
            parts.Add(new DownloadPart { Offset = offset, Length = p.length, Sha256 = p.sha256 });
            offset += p.length;
        }
        if (offset != file.size_bytes) throw new InvalidDataException("Incomplete installer manifest.");
        IndexEntry index = manifest.index;
        if (index == null || !IsHash(index.sha256) || index.offset < 0 || index.size <= 0 ||
                index.size > MaxIndexSize || index.size > file.size_bytes - index.offset)
            throw new InvalidDataException("Invalid installer package index.");
        return new Release {
            Channel = channel, Version = version, VersionText = versionText,
            Hash = file.sha256, Size = file.size_bytes, Parts = parts,
            Index = new DownloadPart { Offset = index.offset, Length = index.size, Sha256 = index.sha256 }
        };
    }
    internal static Release Latest(Func<string,string> read) {
        return LatestForChannel(read, ReleaseChannel.Stable);
    }
    internal static Release LatestForChannel(Func<string,string> read, ReleaseChannel channel) {
        channel = EffectiveChannel(channel);
        string cloud = channel == ReleaseChannel.Debug ? DebugCloudManifest : CloudManifest;
        string git = channel == ReleaseChannel.Debug ? DebugGitManifest : GitManifest;
        try { return ParseForChannel(read(cloud), channel); }
        catch (Exception cloudError) {
            try { return ParseForChannel(read(git), channel); }
            catch (Exception gitError) { throw new AggregateException("Cloudflare / GitHub", cloudError, gitError); }
        }
    }
    internal static string ReadManifest(string url) {
        var request = (HttpWebRequest)WebRequest.Create(url);
        request.UserAgent = "EDF6AllForces-Setup";
        request.Timeout = request.ReadWriteTimeout = 6000;
        using (var response = (HttpWebResponse)request.GetResponse())
        using (var body = response.GetResponseStream())
        using (var bytes = new MemoryStream()) {
            if (response.ResponseUri.Scheme != Uri.UriSchemeHttps || response.StatusCode != HttpStatusCode.OK)
                throw new InvalidDataException("Unexpected manifest response.");
            var buffer = new byte[16384];
            int count;
            while ((count = body.Read(buffer, 0, buffer.Length)) != 0) {
                if (bytes.Length + count > 1024 * 1024) throw new InvalidDataException("Manifest too large.");
                bytes.Write(buffer, 0, count);
            }
            return new UTF8Encoding(false, true).GetString(bytes.ToArray());
        }
    }
}
