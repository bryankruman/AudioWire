#Requires -Version 7
# Pings each target every 20 ms, about as often as audio packets leave, and reports lost and
# late replies. Give the iPhone and something wired, such as the router, to tell the iPhone's
# Wi-Fi from the rest of the network. Writes one "sent_ms,round_trip_ms" file per target
# (-1 = lost), which `audio_stress --trace NAME file.csv` plays back.
#   ./scripts/measure-link.ps1 -Targets 192.168.1.50,192.168.1.1 -Seconds 60
param(
    [Parameter(Mandatory)][string[]]$Targets,
    [int]$Seconds = 60,
    [int]$IntervalMs = 20,
    [string]$OutputFolder = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build/link')
)
$ErrorActionPreference = 'Stop'
# `pwsh -File` passes a list as one string.
$Targets = @($Targets -split ',' | ForEach-Object Trim | Where-Object { $_ })
$folder = (New-Item -ItemType Directory -Force $OutputFolder).FullName
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net.NetworkInformation;
using System.Threading;
using System.Threading.Tasks;
public static class LinkMeter {
    static async Task<double> Once(string target) {
        try {
            using (var ping = new Ping()) {
                var reply = await ping.SendPingAsync(target, 1500, new byte[160]);
                return reply.Status == IPStatus.Success ? reply.RoundtripTime : -1;
            }
        } catch (PingException) { return -1; }
    }
    public static string Run(string target, int seconds, int interval, string file) {
        int count = seconds * 1000 / interval;
        var sent = new double[count];
        var tasks = new Task<double>[count];
        var clock = Stopwatch.StartNew();
        for (int i = 0; i < count; ++i) {
            while (clock.Elapsed.TotalMilliseconds < i * (double)interval) Thread.Sleep(1);
            sent[i] = clock.Elapsed.TotalMilliseconds;
            tasks[i] = Task.Run(() => Once(target));
        }
        Task.WaitAll(tasks);
        var times = tasks.Select(t => t.Result).ToArray();
        var culture = System.Globalization.CultureInfo.InvariantCulture;
        File.WriteAllLines(file, times.Select((t, i) => string.Format(culture, "{0:F1},{1}", sent[i], t)));
        var good = times.Where(t => t >= 0).OrderBy(t => t).ToArray();
        if (good.Length == 0) return target + ": no reply";
        Func<double, double> at = f => good[Math.Min(good.Length - 1, (int)(f * good.Length))];
        Func<double, int> episodes = limit => {
            int found = 0; bool inside = false;
            foreach (var t in times) { bool bad = t < 0 || t > limit; if (bad && !inside) ++found; inside = bad; }
            return found;
        };
        return string.Format(culture,
            "{0}: {1:F2}% lost, round trip {2} ms typical, {3} ms worst 1%, {4} ms longest; {5} times lost or over 40 ms, {6} over 80 ms",
            target, 100.0 * (count - good.Length) / count, at(.5), at(.99), good.Last(), episodes(40), episodes(80));
    }
}
'@
$Targets | ForEach-Object -Parallel {
    $file = Join-Path $using:folder (($_ -replace '[^\w.-]', '_') + '.csv')
    [LinkMeter]::Run($_, $using:Seconds, $using:IntervalMs, $file)
} -ThrottleLimit 8
Write-Output "Recordings: $folder"
