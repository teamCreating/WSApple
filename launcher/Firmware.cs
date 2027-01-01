using System.Net;
using System.Net.Http.Headers;
using System.Security.Cryptography;

namespace Launcher;

internal static class Firmware
{
    const string Url = "https://updates.cdn-apple.com/2026FallFCS/316d9049-de2d-4748-8abe-9554b3ec0dbf/iPhone14,7_27.3_24C69_Restore.ipsw";
    internal static string FileName => Path.GetFileName(Url);
    internal static string PartName => FileName + ".part";
    const long Size = 11638570565;
    const string Digest = "a847a17a4acb3d44819581c376b27cbcdd4f6af8f6bb6d3eac3166145c08c048";
    static readonly HttpClient Client = new();

    internal static async Task<string> Download(string storage, IProgress<(bool Checking, long Bytes, long Total)> progress, CancellationToken token)
    {
        var path = Path.Combine(storage, FileName);
        var part = Path.Combine(storage, PartName);
        var cached = File.Exists(path);
        using (var file = new FileStream(cached ? path : part, cached ? FileMode.Open : FileMode.OpenOrCreate,
                   cached ? FileAccess.Read : FileAccess.ReadWrite, cached ? FileShare.Read : FileShare.None, 131072, true))
        {
            if (!cached && file.Length < Size)
            {
                var drive = new DriveInfo(Path.GetPathRoot(path)!);
                if (drive.AvailableFreeSpace < Size - file.Length + 11L * 1024 * 1024 * 1024)
                    throw new IOException("下载和安装所需空间不足，请更改位置或选择本地 IPSW。");
                using var request = new HttpRequestMessage(HttpMethod.Get, Url);
                if (file.Length > 0) request.Headers.Range = new RangeHeaderValue(file.Length, null);
                using var response = await Client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, token);
                response.EnsureSuccessStatusCode();
                if (response.StatusCode == HttpStatusCode.PartialContent)
                {
                    if (response.Content.Headers.ContentRange?.From != file.Length)
                        throw new IOException("CDN 返回的续传位置不匹配。");
                }
                else file.SetLength(0);
                file.Position = file.Length;
                using var stream = await response.Content.ReadAsStreamAsync(token);
                var buffer = new byte[262144];
                var clock = System.Diagnostics.Stopwatch.StartNew();
                progress.Report((false, file.Position, Size));
                while (file.Position < Size)
                {
                    var count = await stream.ReadAsync(buffer, token);
                    if (count == 0 || file.Position + count > Size) throw new IOException("下载长度异常，请重试。");
                    await file.WriteAsync(buffer.AsMemory(0, count), token);
                    if (clock.ElapsedMilliseconds < 200) continue;
                    progress.Report((false, file.Position, Size));
                    clock.Restart();
                }
            }
            file.Position = 0;
            progress.Report((true, 0, Size));
            using var sha = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            var block = new byte[1024 * 1024];
            var timer = System.Diagnostics.Stopwatch.StartNew();
            int read;
            while ((read = await file.ReadAsync(block, token).ConfigureAwait(false)) > 0)
            {
                sha.AppendData(block, 0, read);
                if (timer.ElapsedMilliseconds < 200) continue;
                progress.Report((true, file.Position, Size));
                timer.Restart();
            }
            var hash = sha.GetHashAndReset();
            if (file.Length != Size || !hash.AsSpan().SequenceEqual(Convert.FromHexString(Digest)))
            {
                if (cached) throw new IOException($"校验失败，请移走损坏的文件后重试。{path}");
                file.SetLength(0);
                throw new IOException("固件校验失败，请重新下载。");
            }
        }
        if (!cached) File.Move(part, path);
        return path;
    }
}
