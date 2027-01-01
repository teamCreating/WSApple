# JIT 2 directory lookup on Windows x64

On 2027-01-01 (UTC+08:00) the unit probe compared c898165 with the compact
directory on the same Core Ultra 5 225H. Both used the regular x64 Unicorn
archive without the boot observer. Each section retained 16,384 slots.
The 64 KiB tag directory and packed slot fields together take 5.9375 MiB
per section, down from 6 MiB. Misses can skip the much larger payload area.
The change applies to launchd readers as well as the opt-in peer path.

The table gives median Windows thread cycles per cache request before
and after, across 12 alternating pairs per logical CPU. Percentages compare
the medians. Pages count resident 4 KiB pages across all three reader
views immediately after each loop. Shared pages can also be resident in
other processes. These values do not measure private memory savings.

| Workload | Views | P-core 10 | Change | E-core 4 | Change | Resident pages |
|---|---|---:|---:|---:|---:|---:|
| Miss | Fresh | 5041 → 2418 | −52.0% | 5587 → 2588 | −53.7% | 4608 → 48 |
| Mixed | Fresh | 4855 → 2655 | −45.3% | 5319 → 2942 | −44.7% | 4608 → 600 |
| Root | Fresh | 3194 → 2535 | −20.6% | 4105 → 3055 | −25.6% | 3018 → 1552 |
| Proxy | Fresh | 4097 → 2565 | −37.4% | 4894 → 3038 | −37.9% | 4608 → 1552 |
| Miss | Warm | 2433 → 1935 | −20.5% | 2726 → 2217 | −18.7% | 4608 → 48 |
| Mixed | Warm | 2440 → 1881 | −22.9% | 2679 → 2190 | −18.2% | 4608 → 600 |
| Root | Warm | 1526 → 1511 | −1.0% | 2167 → 1815 | −16.2% | 3018 → 1552 |
| Proxy | Warm | 1670 → 1477 | −11.6% | 2173 → 1791 | −17.6% | 4608 → 1552 |

Each run published three distinct ADD and B instruction streams at the
same addresses. The consumer made 8,192 requests in ascending order.
Miss changed the first word at every site. Mixed selected the proxy word
every twelfth site. Root and proxy requested the corresponding stream.
Index collisions limit coverage. Both archives gave 0, 612, 7,242 and 7,242
reuses respectively. The mixed case used fewer cycles in all 12 pairs on
each core in both phases. Warm root on the P-core improved in only six pairs.

Fresh readers start with new read-only views. Warm readers retain those views
and flush the local translation cache before repeating. Timing covers the
request loop including fallback translation and local insertion. The probe
does not execute guest code. The separate native regression executes real
guest blocks, validates register results and guards unavailable pages.
Uniform instructions, sequential PCs, a single active test thread, clock
changes and background traffic limit generalization to a system boot.

## Reproduction

Build each archive in its own checkout with `tools/build-unicorn.ps1` using
the same Zig installation and pinned Unicorn source. From this checkout's
`iNT` directory run the following for each archive directory `$dir`. Select
a logical processor in the current processor group using `$cpu`.

```powershell
& $zig cc -target x86_64-windows-gnu -O2 -Wall -Wextra "-I$dir/include" tests/unicorn_native_probe.c "$dir/unicorn.a" -lpsapi -o "$dir/probe.exe"
& "$dir/probe.exe" $cpu
```

Run A then B on odd rounds and B then A on even rounds. The [raw data](directory.csv)
include the three publication rows in root, early, proxy order before each set
of reader measurements. Timing is diagnostic. Unit correctness has no speed
threshold.
