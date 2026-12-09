using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Net;
using System.Security.Cryptography;
using System.Threading.Tasks;

// A verified byte range of the release ZIP: a manifest part, the index member or one content-defined chunk.
internal sealed class DownloadPart {
    public long Offset { get; set; }
    public long Length { get; set; }
    public string Sha256 { get; set; }
}

// Downloads chunks of the release ZIP as byte ranges and keeps each verified chunk as <cache>/<sha256>, so an
// interrupted transfer resumes with whatever already passed its check.
internal static class SegmentTransfer {
    internal const int Connections = 12;
    internal const long MaxRequest = 16L << 20;
    internal const long MaxChunk = 4L << 20;
    // GitHub limits individual release assets to less than 2 GiB; larger packages are published as
    // GitZip + ".part-NNN" assets cut at the manifest's part boundaries.
    internal const long GitHubSplitAt = 1L << 31;

    internal static bool IsDigest(string value) {
        if (value == null || value.Length != 64) return false;
        foreach (char c in value) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        return true;
    }

    internal static string Digest(byte[] data, int count) {
        using (SHA256 sha = SHA256.Create())
            return Hex(sha.ComputeHash(data, 0, count));
    }

    internal static string Hex(byte[] hash) {
        return BitConverter.ToString(hash).Replace("-", "").ToLowerInvariant();
    }

    internal static string CachePath(string cache, string sha256) {
        return Path.Combine(cache, sha256);
    }

    // The cached chunk's bytes when present and intact; a damaged file is removed so it is downloaded again.
    internal static byte[] ReadCached(string cache, DownloadPart chunk) {
        string path = CachePath(cache, chunk.Sha256);
        if (!File.Exists(path)) return null;
        byte[] data = File.ReadAllBytes(path);
        if (data.LongLength == chunk.Length && Digest(data, data.Length) == chunk.Sha256) return data;
        File.Delete(path);
        return null;
    }

    private sealed class Segment {
        internal string Url;
        internal long Start;
        internal long End;
        internal long Total;
    }

    // One HTTP range after another, read as a single stream; every response must be exactly the requested range.
    private sealed class RangeReader : IDisposable {
        private readonly Queue<Segment> pending;
        private HttpWebResponse response;
        private Stream body;
        private long left;

        internal RangeReader(IEnumerable<Segment> segments) {
            pending = new Queue<Segment>(segments);
        }

        private void Open(Segment s) {
            HttpWebRequest req = (HttpWebRequest)WebRequest.Create(s.Url);
            req.UserAgent = "EDF6AllForces-Setup";
            req.ReadWriteTimeout = req.Timeout = 30000;
            req.ServicePoint.ConnectionLimit = Math.Max(Connections, req.ServicePoint.ConnectionLimit);
            req.AddRange(s.Start, s.End);
            response = (HttpWebResponse)req.GetResponse();
            string expected = String.Format(CultureInfo.InvariantCulture, "bytes {0}-{1}/{2}", s.Start, s.End, s.Total);
            long length = s.End - s.Start + 1;
            if (response.StatusCode != HttpStatusCode.PartialContent || response.Headers["Content-Range"] != expected)
                throw new InvalidDataException("Range response did not match the requested ZIP bytes.");
            if (response.ContentLength >= 0 && response.ContentLength != length)
                throw new InvalidDataException("Unexpected range length.");
            body = response.GetResponseStream();
            left = length;
        }

        private void Close() {
            if (body != null) {
                bool oversized = body.ReadByte() != -1;
                body.Dispose();
                body = null;
                if (oversized) throw new InvalidDataException("Oversized range response.");
            }
            if (response != null) { response.Close(); response = null; }
        }

        internal void ReadExactly(byte[] buffer, int count) {
            int at = 0;
            while (at < count) {
                if (body == null || left == 0) {
                    Close();
                    if (pending.Count == 0) throw new InvalidDataException("Range plan shorter than the data.");
                    Open(pending.Dequeue());
                }
                int n = body.Read(buffer, at, (int)Math.Min(count - at, left));
                if (n == 0) throw new EndOfStreamException("Truncated download.");
                at += n;
                left -= n;
            }
        }

        internal void Finish() {
            if (left != 0 || pending.Count != 0) throw new InvalidDataException("Range plan longer than the data.");
            Close();
        }

        public void Dispose() {
            if (body != null) body.Dispose();
            if (response != null) response.Close();
        }
    }

    // ZIP bytes [start, end] from one origin. Cloudflare and GitHub (< 2 GiB) take ranges of the whole ZIP;
    // a split GitHub package needs one range per overlapped part, in part-local offsets.
    private static List<Segment> Plan(string url, bool split, IList<DownloadPart> parts, long total, long start, long end) {
        var segments = new List<Segment>();
        if (!split) {
            segments.Add(new Segment { Url = url, Start = start, End = end, Total = total });
            return segments;
        }
        for (int i = 0; i < parts.Count; ++i) {
            DownloadPart p = parts[i];
            long a = Math.Max(start, p.Offset), b = Math.Min(end, p.Offset + p.Length - 1);
            if (a > b) continue;
            segments.Add(new Segment {
                Url = url + ".part-" + i.ToString("D3", CultureInfo.InvariantCulture),
                Start = a - p.Offset, End = b - p.Offset, Total = p.Length
            });
        }
        return segments;
    }

    private static void Store(string cache, DownloadPart chunk, byte[] data) {
        string path = CachePath(cache, chunk.Sha256);
        string tmp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try {
            using (var file = new FileStream(tmp, FileMode.CreateNew, FileAccess.Write, FileShare.None)) {
                file.Write(data, 0, (int)chunk.Length);
                file.Flush(true);
            }
            if (File.Exists(path)) File.Replace(tmp, path, null);
            else File.Move(tmp, path);
        } finally { if (File.Exists(tmp)) File.Delete(tmp); }
    }

    // Contiguous chunks (ascending ZIP offset), fetched with one request per attempt from the first one not yet stored.
    private static void GetRange(string cf, string github, long total, IList<DownloadPart> parts, List<DownloadPart> run,
                                 bool[] stored, string cache, Action<long> done) {
        byte[] buffer = new byte[MaxChunk];
        Exception last = null;
        for (int attempt = 0; attempt < 4; ++attempt) {
            int first = Array.IndexOf(stored, false);
            if (first < 0) return;
            bool fromGit = attempt % 2 == 1;
            string origin = fromGit ? github : cf;
            if (String.IsNullOrEmpty(origin)) continue;
            DownloadPart tail = run[run.Count - 1];
            var segments = Plan(origin, fromGit && total >= GitHubSplitAt, parts, total,
                                run[first].Offset, tail.Offset + tail.Length - 1);
            try {
                using (var reader = new RangeReader(segments)) {
                    for (int i = first; i < run.Count; ++i) {
                        int length = (int)run[i].Length;
                        reader.ReadExactly(buffer, length);
                        if (stored[i]) continue;
                        if (Digest(buffer, length) != run[i].Sha256)
                            throw new InvalidDataException("Chunk SHA-256 mismatch at ZIP offset " +
                                                           run[i].Offset.ToString(CultureInfo.InvariantCulture) + ".");
                        Store(cache, run[i], buffer);
                        stored[i] = true;
                        done(run[i].Length);
                    }
                    reader.Finish();
                }
                return;
            }
            catch (WebException e) { if (e.Response != null) e.Response.Close(); last = e; }
            catch (InvalidDataException e) { last = e; }
            catch (IOException e) { last = e; }
        }
        if (Array.IndexOf(stored, false) >= 0)
            throw new IOException("Unable to download verified ZIP bytes at offset " +
                                  run[0].Offset.ToString(CultureInfo.InvariantCulture), last);
    }

    // Downloads every chunk into the cache (chunks must have distinct SHA-256s and lie inside the ZIP).
    // Adjacent chunks share requests of at most MaxRequest bytes; Connections requests run at once.
    // progress(done, total) counts verified bytes of these chunks.
    public static void Fetch(string cfUrl, string githubUrl, long total, IList<DownloadPart> parts,
                             IList<DownloadPart> chunks, string cache, Action<long,long> progress) {
        if (total <= 0) throw new InvalidDataException("Invalid package size.");
        if (total >= GitHubSplitAt) {
            long next = 0;
            if (parts == null || parts.Count == 0) throw new InvalidDataException("Split package without parts.");
            foreach (DownloadPart p in parts) {
                if (p == null || p.Offset != next || p.Length <= 0) throw new InvalidDataException("Invalid package segment.");
                next += p.Length;
            }
            if (next != total) throw new InvalidDataException("Incomplete package manifest.");
        }
        var sorted = new List<DownloadPart>(chunks);
        var seen = new HashSet<string>(StringComparer.Ordinal);
        long need = 0;
        foreach (DownloadPart c in sorted) {
            if (c == null || !IsDigest(c.Sha256) || c.Offset < 0 || c.Length <= 0 || c.Length > MaxChunk ||
                    c.Length > total - c.Offset || !seen.Add(c.Sha256))
                throw new InvalidDataException("Invalid chunk request.");
            need += c.Length;
        }
        sorted.Sort(delegate(DownloadPart x, DownloadPart y) { return x.Offset.CompareTo(y.Offset); });
        var runs = new List<List<DownloadPart>>();
        List<DownloadPart> current = null;
        long currentBytes = 0;
        foreach (DownloadPart c in sorted) {
            DownloadPart prev = current == null ? null : current[current.Count - 1];
            if (prev == null || prev.Offset + prev.Length != c.Offset || currentBytes + c.Length > MaxRequest) {
                current = new List<DownloadPart>();
                currentBytes = 0;
                runs.Add(current);
            }
            current.Add(c);
            currentBytes += c.Length;
        }
        Directory.CreateDirectory(cache);
        object gate = new object();
        long completed = 0;
        if (progress != null) progress(0, need);
        var failures = new ConcurrentQueue<Exception>();
        // Every range runs even when another fails, so a retry only needs what is still missing.
        Parallel.For(0, runs.Count, new ParallelOptions { MaxDegreeOfParallelism = Connections }, i => {
            try {
                GetRange(cfUrl, githubUrl, total, parts, runs[i], new bool[runs[i].Count], cache, delegate(long n) {
                    lock (gate) {
                        completed += n;
                        if (progress != null) progress(completed, need);
                    }
                });
            } catch (Exception e) { failures.Enqueue(e); }
        });
        if (!failures.IsEmpty) throw new AggregateException("Download incomplete; verified chunks were kept.", failures);
    }
}
