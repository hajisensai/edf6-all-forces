using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Threading.Tasks;

internal sealed class DownloadPart {
    public long Offset { get; set; }
    public long Length { get; set; }
    public string Sha256 { get; set; }
}

internal static class SegmentTransfer {
    // Keep verified pieces across restarts. The digest names the release, so a newer manifest
    // cannot silently reuse a partial download belonging to another version.
    private const int Connections = 12;
    internal const long GitHubSplitAt = 1L << 31;
    private static readonly StringComparison HexComparison = StringComparison.OrdinalIgnoreCase;

    private static bool IsDigest(string value) {
        if (value == null || value.Length != 64) return false;
        foreach (char c in value) if (!Uri.IsHexDigit(c)) return false;
        return true;
    }

    private static string Digest(Stream stream) {
        using (SHA256 sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(stream)).Replace("-", "");
    }

    private static bool Matches(string path, long size, string digest) {
        if (!File.Exists(path)) return false;
        using (FileStream file = File.OpenRead(path))
            return file.Length == size && String.Equals(Digest(file), digest, HexComparison);
    }

    private static void Receive(string url, bool range, DownloadPart part, long total, string temporary) {
        HttpWebRequest req = (HttpWebRequest)WebRequest.Create(url);
        req.UserAgent = "EDF6AllForces-Setup";
        req.ReadWriteTimeout = req.Timeout = 30000;
        req.ServicePoint.ConnectionLimit = Math.Max(Connections, req.ServicePoint.ConnectionLimit);
        long end = part.Offset + part.Length - 1;
        if (range) req.AddRange(part.Offset, end);
        using (HttpWebResponse response = (HttpWebResponse)req.GetResponse()) {
            string expected = String.Format(CultureInfo.InvariantCulture, "bytes {0}-{1}/{2}", part.Offset, end, total);
            if (range && (response.StatusCode != HttpStatusCode.PartialContent ||
                          response.Headers["Content-Range"] != expected))
                throw new InvalidDataException("Range response did not match the requested ZIP segment.");
            if (!range && response.StatusCode != HttpStatusCode.OK)
                throw new InvalidDataException("Incomplete package part.");
            if (response.ContentLength >= 0 && response.ContentLength != part.Length)
                throw new InvalidDataException("Unexpected segment length.");
            using (Stream input = response.GetResponseStream())
            using (FileStream file = File.Create(temporary))
            using (SHA256 hash = SHA256.Create())
            using (CryptoStream verified = new CryptoStream(file, hash, CryptoStreamMode.Write)) {
                byte[] block = new byte[65536];
                long left = part.Length;
                while (left > 0) {
                    int count = input.Read(block, 0, (int)Math.Min(left, block.Length));
                    if (count == 0) throw new EndOfStreamException("Truncated download.");
                    verified.Write(block, 0, count);
                    left -= count;
                }
                if (input.ReadByte() != -1) throw new InvalidDataException("Oversized segment.");
                verified.FlushFinalBlock();
                if (!String.Equals(BitConverter.ToString(hash.Hash).Replace("-", ""), part.Sha256, HexComparison))
                    throw new InvalidDataException("Segment SHA-256 mismatch.");
            }
        }
    }

    internal static void GetPart(string cf, string github, int index, DownloadPart part, long total, string path) {
        if (Matches(path, part.Length, part.Sha256)) return;
        string tmp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        Exception last = null;
        try {
            for (int attempt = 0; attempt < 4; ++attempt) {
                bool fromGit = (attempt % 2 == 1);
                string origin = fromGit ? github : cf;
                if (String.IsNullOrEmpty(origin)) continue;
                // GitHub limits individual release assets to less than 2 GiB. Larger packages
                // use the same physical pieces as R2; smaller GitHub ZIPs support byte ranges.
                bool range = fromGit && total < GitHubSplitAt;
                string suffix = "part-" + index.ToString("D3", CultureInfo.InvariantCulture);
                string url = range ? origin : fromGit ? origin + "." + suffix : origin.TrimEnd('/') + "/" + suffix;
                try { Receive(url, range, part, total, tmp); }
                catch (WebException e) { if (e.Response != null) e.Response.Close(); last = e; continue; }
                catch (InvalidDataException e) { last = e; continue; }
                catch (IOException e) { last = e; continue; }
                if (File.Exists(path)) File.Replace(tmp, path, null);
                else File.Move(tmp, path);
                return;
            }
            throw new IOException("Unable to download verified segment " + index, last);
        } finally { if (File.Exists(tmp)) File.Delete(tmp); }
    }

    public static void Fetch(string cfPartsBase, string githubZip, long total, string sha256,
                             IList<DownloadPart> parts, string cache, string output, Action<long,long> progress) {
        if (total <= 0 || !IsDigest(sha256) || parts == null || parts.Count == 0 || parts.Count > 999)
            throw new InvalidDataException("Invalid package manifest.");
        long next = 0;
        foreach (DownloadPart p in parts) {
            if (p == null || p.Offset != next || p.Length <= 0 || p.Length > total - next || !IsDigest(p.Sha256))
                throw new InvalidDataException("Invalid package segment.");
            next += p.Length;
        }
        if (next != total) throw new InvalidDataException("Incomplete package manifest.");
        string dir = Path.Combine(cache, sha256.ToLowerInvariant());
        Directory.CreateDirectory(dir);
        string[] files = new string[parts.Count];
        object gate = new object();
        long completed = 0;
        Parallel.For(0, parts.Count, new ParallelOptions { MaxDegreeOfParallelism = Connections }, i => {
            DownloadPart part = parts[i];
            files[i] = Path.Combine(dir, i.ToString("D3", CultureInfo.InvariantCulture) + ".part");
            GetPart(cfPartsBase, githubZip, i, part, total, files[i]);
            lock (gate) {
                completed += part.Length;
                if (progress != null) progress(completed, total);
            }
        });
        string combined = output + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try {
            using (FileStream dest = File.Create(combined))
            using (SHA256 hash = SHA256.Create())
            using (CryptoStream verified = new CryptoStream(dest, hash, CryptoStreamMode.Write)) {
                foreach (string partFile in files)
                    using (FileStream input = File.OpenRead(partFile)) input.CopyTo(verified);
                verified.FlushFinalBlock();
                if (dest.Length != total || !String.Equals(BitConverter.ToString(hash.Hash).Replace("-", ""), sha256, HexComparison))
                    throw new InvalidDataException("ZIP SHA-256 mismatch.");
                dest.Flush(true);
            }
            if (File.Exists(output)) File.Replace(combined, output, null);
            else File.Move(combined, output);
        } finally { if (File.Exists(combined)) File.Delete(combined); }
    }
}
