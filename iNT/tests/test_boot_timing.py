import tempfile
import unittest
from pathlib import Path

from boot_timing import analyze


class TimingTests(unittest.TestCase):
    def test_sparse_milestones_do_not_fabricate_trace_windows(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text(
                "boot-clock divisor=1\nmetric-first-clock tick=12\nmetric-spawn pid=7 suspended=0 tick=44\n")
            image = "system-image pid=7 parent=1 uid=501 gid=501 version=61 platform=1 path=/usr/libexec/lsd\n"
            app = "metric-plist tick=80 path=/Applications/A.app/Info.plist\n"
            (root / "workers/7.stderr.log").write_text(
                app + image + "metric-first-clock tick=55\n" + app + app.replace("80", "81") +
                app.replace("A.app", "nested/B.app") + "metric-plist limit-reached\n" +
                image.replace("lsd", "other") + app.replace("A.app", "invalid.app"))
            data = analyze(root)
            self.assertEqual(data["windows"], {})
            self.assertEqual(data["launchdFirstTick"], 12)
            self.assertEqual(data["workerMilestones"]["7"],
                             {"spawns": [{"tick": 44, "suspended": False}], "firstTicks": {"61": 55}})
            sample = data["launchServices"]["7"]["61"]
            self.assertEqual(sample["appTicks"], {"/Applications/A.app": 80})
            self.assertTrue(sample["manifestLimitReached"])

    def test_extension_manifest_layouts_and_image_boundaries(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text("")
            image = "system-image pid=7 parent=1 uid=501 gid=501 version=61 platform=1 path=/usr/libexec/lsd\n"
            base = "/System/Library/ExtensionKit/"

            def sample(tick, path):
                return f"metric-plist tick={tick} path={base}{path}.appex/Info.plist\n"

            (root / "workers/7.stderr.log").write_text(
                image + sample(41, "Extensions/A") + sample(42, "Extensions/A") + sample(43, "B") +
                sample(44, "Other/C") + sample(45, "Extensions/A.appex/PlugIns/C") +
                image.replace("version=61", "version=62").replace("uid=501", "uid=0") +
                sample(46, "Extensions/C") + image.replace("version=61", "version=63") +
                sample(47, "Extensions/A") + "metric-plist allocation-failed\n" +
                sample(48, "Extensions/D").rstrip())
            samples = analyze(root)["launchServices"]["7"]
            self.assertEqual(samples["61"]["extensionTicks"], {
                base + "Extensions/A.appex": 41, base + "B.appex": 43})
            self.assertNotIn("extensionTicks", samples["62"])
            self.assertEqual(samples["63"]["extensionTicks"], {base + "Extensions/A.appex": 47})
            self.assertTrue(samples["63"]["manifestAllocationFailed"])
            self.assertNotIn("manifestLimitReached", samples["63"])

    def test_spawn_stages_require_a_complete_record(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            row = ("metric-spawn pid=8 suspended=1 tick=44 open_us=1 check_us=2 prepare_us=3 "
                   "streams_us=0 configure_us=4 create_us=5000000 publish_us=6")
            (root / "startup.stderr.log").write_text(
                row + "\n" + row.split(" publish_us")[0] + "\n" + row.replace("open_us=1", "open_us=-1") + "\n" + row)
            data = analyze(root)
            self.assertEqual(data["workerMilestones"]["8"]["spawns"], [
                dict(tick=44, suspended=True, stages=dict(open_us=1, check_us=2, prepare_us=3,
                     streams_us=0, configure_us=4, create_us=5000000, publish_us=6))])
            self.assertEqual(data["windows"], {})

    def test_lsd_costs_stop_at_exec_and_reject_regression(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text("")
            image = "system-image pid=12 parent=1 uid=501 gid=501 version=60 platform=1 path=/usr/libexec/lsd\n"
            trap = "iUWPLsdTrap end_ms=5000 trap=220 calls=30 total_us=15000 peak_us=4000\n"
            budget = "iUWPLsdBudget end_ms=5000 charged=1234\n"
            (root / "workers/12.stderr.log").write_text(
                trap + image + budget + trap + trap.replace("5000 ", "6000 ", 1) +
                budget.replace("1234", "123").replace("5000", "7000") +
                image.replace("lsd", "other") + trap)
            data = analyze(root)["launchServices"]["12"]["60"]
            self.assertEqual((data["endMs"], data["charged"]), (5000, 1234))
            self.assertEqual(data["traps"][220]["calls"], 60)

    def test_provider_costs_follow_verified_exec_only(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text("")
            image = "system-image pid=14 parent=1 uid=0 gid=0 version=33 platform=1 path=/usr/sbin/cfprefsd\n"
            row = "iUWPProviderTrap end_ms=5020 trap=95 calls=4 total_us=15200 peak_us=12000\n"
            (root / "workers/14.stderr.log").write_text(
                row + image.replace("platform=1", "platform=0") + row + image + row + row +
                row.replace("12000", "19000") + image.replace("cfprefsd", "other") + row)
            result = analyze(root)
            self.assertEqual(result["launchServices"], {})
            entry = result["indexProviders"]["14"]["33"]
            self.assertEqual(entry["path"], "/usr/sbin/cfprefsd")
            self.assertEqual(entry["traps"][95], dict(calls=8, totalUs=30400, peakUs=12000, peakEndMs=5020))

    def test_provider_rename_stages_use_complete_rows(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text("")
            image = "system-image pid=14 parent=1 uid=0 gid=0 version=33 platform=1 path=/usr/libexec/containermanagerd\n"
            row = "iUWPProviderRename source_us=10 target_us=20 commit_us=35 cleanup_us=9 flush_us=1\n"
            (root / "workers/14.stderr.log").write_text(
                row + image + row + row.replace("commit_us=35", "commit_us=50") + row[:-3])
            renames = analyze(root)["indexProviders"]["14"]["33"]["renames"]
            self.assertEqual(renames["calls"], 2)
            self.assertEqual(renames["totals"]["commit_us"], 85)
            self.assertEqual((renames["peak"]["total_us"], renames["peak"]["line"]), (90, 4))

    def test_container_moves_count_complete_results_by_image_and_destination(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text("")
            image = "system-image pid=14 parent=1 uid=0 gid=0 version=33 platform=1 path=/usr/libexec/containermanagerd\n"
            row = ("pc=23fd884ac rename[128] 500015000 500015400 "
                   "path=/private/var/mobile/Containers/Staging/82B4B321-3DDA-4E49-90EA-7D6602D74E79 "
                   "path=/private/var/mobile/Containers/Data/PluginKitPlugin/F103F940-194D-4D76-9470-686ED897CEC5 -> ")
            failed = row + "errno d\n"
            (root / "workers/14.stderr.log").write_bytes((
                failed + image.replace("platform=1", "platform=0") + failed + image +
                row + "0\r\n" + failed + failed + row + "errno 23\n" +
                row.replace("PluginKitPlugin", "Application") + "0\n" +
                failed.replace("Data/PluginKitPlugin", "Shared/AppGroup") +
                failed.replace("/Data/", "/Dead/") + failed.replace("/Staging/", "/tmp/") +
                image.replace("33", "34") + row + "0\n" +
                image.replace("containermanagerd", "cfprefsd") + failed +
                image + failed.rstrip()).encode())
            providers = analyze(root)["indexProviders"]["14"]
            moves = providers["33"]["containerMoves"]
            self.assertEqual(moves["Data/PluginKitPlugin"],
                             dict(succeeded=1, failed=3, errnoCounts={"13": 2, "35": 1}, firstFailureLine=6))
            self.assertEqual(moves["Data/Application"], dict(succeeded=1, failed=0, errnoCounts={}))
            self.assertEqual(moves["Shared/AppGroup"],
                             dict(succeeded=0, failed=1, errnoCounts={"13": 1}, firstFailureLine=10))
            self.assertEqual(providers["34"]["containerMoves"]["Data/PluginKitPlugin"],
                             dict(succeeded=1, failed=0, errnoCounts={}))

    def test_server_lock_windows_are_deltas(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            row = ("iUWPBootPoll pid=27 calls=1024 names=42000 pending=96 "
                   "wait_us=501 held_us=162 sender_us=42\n")
            (root / "startup.stderr.log").write_text(
                row * 2 + row.replace("pending=96", "pending=0") +
                row.replace("held_us=162", "held_us=41") + row.replace("calls=1024", "calls=87") +
                row.replace("pid=27", "pid=1") + row[:-6])
            result = analyze(root)["serverPolls"]
            self.assertEqual(result["27"], dict(calls=2048, names=84000, pendingNames=192,
                                                 waitUs=1002, heldUs=324, senderUs=84))
            self.assertEqual(result["1"]["calls"], 1024)
            (root / "boot-polls.log").write_text(row)
            dedicated = analyze(root)["serverPolls"]
            self.assertEqual(set(dedicated), {"27"})
            self.assertEqual(dedicated["27"]["calls"], 1024)

    def test_init_poll_snapshot(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "startup.stderr.log").write_text(
                "iUWPInitPoll scans=128 overdue=40 poll_us=384000 wakes=5 watched=4096 batches=128\n"
                "iUWPInitPoll scans=256 overdue=257 poll_us=490000 wakes=7 watched=6120 batches=256\n"
                "iUWPInitPoll scans=384 overdue=50 poll_us=")
            self.assertEqual(analyze(root)["initPoll"], dict(scans=128, overdue=40, pollUs=384000,
                             wakes=5, watched=4096, batches=128, meanUs=3000, line=1))

    def test_init_poll_costs(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "startup.stderr.log").write_text(
                "iUWPInitPoll scans=128 overdue=40 poll_us=384000 wakes=5 watched=140000 batches=256 "
                "first=128 first_us=160000 first_failed=0 extra=128 extra_us=9000 extra_failed=1 "
                "senders=19 once=30\n")
            sample = analyze(root)["initPoll"]
            self.assertEqual((sample["firstUs"], sample["extraUs"], sample["extraFailed"]), (160000, 9000, 1))
            self.assertEqual((sample["senderQueries"], sample["onceQueries"]), (19, 30))

    def test_board_poll_is_bound_to_the_image_generation(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text("")
            sample = "iUWPSpringBoardPoll scans=128 overdue=7 poll_us=192000 wakes=5 watched=2000 batches=128\n"
            image = ("system-image pid=27 parent=1 uid=501 gid=501 version=42 platform=1 "
                     "path=/System/Library/CoreServices/SpringBoard.app/SpringBoard\n")
            (root / "workers/27.stderr.log").write_text(
                sample + image + sample + image.replace("42", "43").replace("SpringBoard", "Other") + sample)
            report = analyze(root)
            self.assertIsNone(report["initPoll"])
            self.assertEqual(list(report["springBoardPolls"]["27"]), ["42"])
            self.assertEqual(report["springBoardPolls"]["27"]["42"]["line"], 3)

    def test_foreground_poll_uses_current_mobile_image(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text("")
            sample = "iUWPForegroundPoll scans=128 overdue=7 poll_us=192000 wakes=5 watched=2000 batches=128\n"
            image = "system-image pid=14 parent=1 uid=501 gid=501 version=8 platform=1 path=/Applications/Setup.app/Setup\n"
            (root / "workers/14.stderr.log").write_text(
                sample + image + sample + image.replace("uid=501", "uid=0").replace("=8 ", "=9 ") + sample)
            report = analyze(root)
            self.assertEqual(report["springBoardPolls"], {})
            self.assertEqual(list(report["foregroundPolls"]["14"]), ["8"])
            self.assertEqual(report["foregroundPolls"]["14"]["8"]["bundle"], "com.apple.purplebuddy")

    def test_init_trap_intervals(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "startup.stderr.log").write_text(
                "iUWPInitTrap end_ms=5000 trap=-47 calls=6 total_us=800 peak_us=410\n"
                "iUWPInitTrap end_ms=10000 trap=-47 calls=2 total_us=950 peak_us=920\n"
                "iUWPInitTrap end_ms=10000 trap=244 calls=1 total_us=100 peak_us=100\n"
                "iUWPInitTrap end_ms=10000 trap=1 calls=2 total_us=200 peak_us=250\n"
                "iUWPInitTrap end_ms=15000 trap=-47 calls=3 total_us=")
            costs = analyze(root)["initTraps"]
            self.assertEqual(set(costs), {-47, 244})
            self.assertEqual(costs[-47], dict(calls=8, totalUs=1750, peakUs=920, peakEndMs=10000))

    def test_gaps_and_last_sample(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "workers/27.stderr.log").write_text(
                "system-image pid=27 parent=1 uid=501 gid=501 version=42 platform=1 "
                "path=/System/Library/CoreServices/SpringBoard.app/SpringBoard\n"
                "iUWPBootPoll samples=512 overdue_idle=2 poll_us=100 wakes=3\n"
                "iUWPBootPoll samples=1024 overdue_idle=7 poll_us=260 wakes=4 stable=7 unwatched=6 backed_off=5 registered=9 extended=3\n"
                "iUWPBootPoll samples=1536 overdue_idle=")
            receive = ("ipc=recv port=2 id=3 size=24 kr=0 sender=4 "
                       "audit-pid=27 audit-uid=501 audit-gid=501 audit-version=")
            (root / "startup.stderr.log").write_text(
                "boot-clock divisor=4\npc=1 trap[-3] -> 0\n"
                "pc=1 posix_spawn[244] a child-table-full=127/127 -> errno 23\npc=1 posix_spawn[244] b\n"
                f"{receive}41\n{receive}42\npc=1 trap[-3] -> {120000000:x}\n"
                f"guest posix_spawn[244] text\npc=1 trap[-3] -> {126000000:x}\n{receive}42\n")
            report = analyze(root)
            self.assertEqual(report["pollSamples"]["27"]["samples"], 1024)
            self.assertEqual(report["pollSamples"]["27"]["backedOff"], 5)
            self.assertEqual(report["pollSamples"]["27"]["registered"], 9)
            self.assertEqual(report["pollSamples"]["27"]["extended"], 3)
            self.assertEqual(report["windows"][0], dict(seconds=20, spawnUpperSeconds=20,
                                                       spawns=2, fullTable=1, receives=2, springboardReceives=1))
            self.assertIsNone(report["spawnPressure"])
            self.assertEqual(report["windows"][20]["spawnUpperSeconds"], 0)
            self.assertEqual(report["afterLastProbe"]["springboardReceives"], 1)

    def test_spawn_pressure_preserves_other_attempts(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "startup.stderr.log").write_text("")
            (root / "phase5a.json").write_text(
                '{"services":{"com.apple.dmd":{"imageVerified":true,"launchdErrors":['
                '{"line":4,"text":"Deferred spawn of service failed: 35"},'
                '{"line":5,"text":"spawn failed: 350"},'
                '{"line":6,"text":"other error: 35"}]}}}')
            report = analyze(root)
            self.assertEqual(report["spawnPressure"], {"com.apple.dmd": dict(errorLines=[4], imageVerified=True)})

    def test_cpu_samples_keep_exec_boundaries_and_skip_partial_records(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            marker = "system-image pid=24 parent=1 uid=501 gid=501 version={} platform=1 path=/usr/libexec/lsd\n"
            sample = ("iUWPBootCpu host=42 elapsed_ms=5001 process_cpu_ms={} emu_ms=4000 translation_ms=1800 "
                      "interrupt_ms=500 scheduler_ms=200 wait_ms=100 blocks=777 pages=87 tlb_fills=90\n")
            (root / "startup.stderr.log").write_text(sample.format(42))
            (root / "workers/24.stderr.log").write_text(
                sample.format(1) + marker.format(2) + sample.format(30) + marker.format(3) +
                sample.format(100) + sample.format(120) + sample.format(200)[:-8] + "\n" +
                marker.format(4).replace("pid=24", "pid=25") + sample.format(300))
            cpu = analyze(root)["cpuSamples"]
            self.assertEqual(cpu["1"]["launchd"]["process_cpu_ms"], 42)
            self.assertEqual(set(cpu["24"]), {"2", "3"})
            self.assertEqual(cpu["24"]["2"]["process_cpu_ms"], 30)
            self.assertEqual(cpu["24"]["3"]["process_cpu_ms"], 120)
            self.assertEqual(cpu["24"]["3"]["line"], 6)

    def test_cpu_gap_excludes_waits_and_preserves_signed_residency(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            def row(t, cpu, wait, faults, resident):
                return (f"iUWPBootCpu host=42 elapsed_ms={t} process_cpu_ms={cpu} emu_ms=4000 translation_ms=1800 "
                        f"interrupt_ms=500 scheduler_ms=200 wait_ms={wait} blocks=777 pages=87 tlb_fills=90 "
                        f"faults={faults} resident_kib={resident} read_bytes=200 write_bytes=300 other_ops=400\n")
            (root / "startup.stderr.log").write_text(
                row(5000, 100, 400, 100, 500) + row(16000, 900, 600, 121, 400) +
                row(30000, 1000, 14500, 500, 800) + row(45000, 1200, 15000, 510, 900)[:-8])
            sample = analyze(root)["cpuSamples"]["1"]["launchd"]
            self.assertEqual(sample["faults"], 500)
            gap = sample["largestGap"]
            self.assertEqual((gap["startLine"], gap["endLine"], gap["unaccounted_ms"]), (1, 2, 10000))
            self.assertEqual((gap["faults"], gap["resident_change_kib"]), (21, -100))

    def test_worker_load_requires_matching_pid_and_image_version(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text("")
            marker = "system-image pid=24 parent=1 uid=501 gid=501 version=19 platform=1 path=/usr/libexec/lsd\n"
            sample = ("iUWPWorkerLoad pid=24 version=19 initial=1 creation_age_us=1500 prepare_us=8 "
                      "image_us=200 engine_us=12 setup_us=9 load_us=23\n")
            (root / "workers/24.stderr.log").write_text(
                sample + marker + sample + sample.replace("pid=24", "pid=25") +
                sample.replace("version=19", "version=20") + sample[:-5])
            loads = analyze(root)["workerLoads"]
            self.assertEqual(set(loads), {"24"})
            self.assertEqual(set(loads["24"]), {"19"})
            self.assertEqual(loads["24"]["19"]["load_us"], 23)

    def test_host_probe_does_not_replace_first_guest_clear(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "workers").mkdir()
            (root / "startup.stderr.log").write_text("boot-gpu-probe clear=1 elapsed_ms=71\n")
            (root / "workers/58.stderr.log").write_text(
                "system-image pid=58 parent=1 uid=501 gid=501 version=27 platform=1 path=/usr/libexec/backboardd\n"
                "pc=a system-gpu pid=59 clear=1x1 result=1 kr=0\n"
                "pc=b system-gpu pid=58 clear=1x1 result=0 lock-ms=10001 reply-ms=0 status=258 kr=5\n"
                "pc=c system-gpu pid=58 clear=1x1 result=1 kr=0\n")
            report = analyze(root)
            self.assertEqual(report["gpuProbe"], dict(result=1, elapsedMs=71, line=1))
            self.assertEqual(report["firstWorkerClears"], {"58": {"27": dict(
                attempts=2, line=3, result=0, lockMs=10001, replyMs=0, status=258)}})

    def test_normal_clock_divisor_one(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "startup.stderr.log").write_text(
                "boot-clock divisor=1\n"
                "pc=1 trap[-3] -> 0\n"
                f"pc=1 trap[-3] -> {24_000_000 * 20:x}\n"
                f"pc=1 trap[-3] -> {24_000_000 * 25:x}\n")
            report = analyze(root)
            self.assertEqual(report["divisor"], 1)
            self.assertEqual(report["windows"][0]["seconds"], 20.0)
            self.assertEqual(report["windows"][20]["seconds"], 5.0)

    def test_bad_clock(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            for divisor, ticks in [(0, [1]), (4, [3, 2])]:
                (root / "startup.stderr.log").write_text(
                    f"boot-clock divisor={divisor}\n" + "".join(f"pc=1 trap[-3] -> {tick}\n" for tick in ticks))
                with self.assertRaises(ValueError):
                    analyze(root)
            (root / "startup.stderr.log").write_text(
                "boot-clock divisor=1\npc=1 trap[-3] -> 1\nboot-clock divisor=4\npc=1 trap[-3] -> 2\n")
            with self.assertRaises(ValueError):
                analyze(root)


if __name__ == "__main__":
    unittest.main()
