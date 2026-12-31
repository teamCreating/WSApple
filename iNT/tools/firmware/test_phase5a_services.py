from pathlib import Path
import tempfile
import unittest

from phase5a_services import (driver_executable, driver_plists, early_helpers, framework_metadata, framework_models,
                              launch_plists, location, missing_files, programs, resources, safari_resources,
                              service_tree_files, stock_files, STOCK_TREES, supporting_files, unexpected_gaps)


class ServicePaths(unittest.TestCase):
    def test_stock_bundles_require_identity_assets_and_signature(self):
        listing = [f"{tree}/{name}" for tree in STOCK_TREES if tree.endswith(".app")
                   for name in (Path(tree).stem, "Info.plist", "Assets.car", "_CodeSignature/CodeResources")]
        listing.append("private/var/staged_system_apps/Reminders.app/PlugIns/Example.appex/Info.plist")
        self.assertEqual(stock_files(listing), {"/" + item for item in listing})
        for index in range(4):
            with self.assertRaisesRegex(ValueError, "Incomplete system application"):
                stock_files(listing[:index] + listing[index + 1:])
        for bad in ("Other.app/Info.plist", "Health.app/Library/SharedWebCredentials/example.json"):
            with self.assertRaises(ValueError):
                stock_files(listing + ["private/var/staged_system_apps/" + bad])

    def test_launcher_exceptions_require_matching_build_device_and_opt_in(self):
        gaps = {"/usr/sbin/sntpd", "/sbin/launchd"}
        self.assertEqual(unexpected_gaps(gaps, "24C69", "D27AP", True), {"/sbin/launchd"})
        self.assertEqual(unexpected_gaps(gaps, "24C69", "d27ap"), gaps)
        self.assertEqual(unexpected_gaps(gaps, "24C70", "d27ap", True), gaps)
        self.assertEqual(unexpected_gaps(gaps, "24C69", "d28ap", True), gaps)

    def test_usd_resources_fill_existing_os_tree_without_dylib_links(self):
        paths = ["usr/lib/usd/usd/plugInfo.json",
                 "usr/lib/usd/usd/glf/resources/plugInfo.json",
                 "usr/lib/usd/usd/glf/resources/shaders/pcfShader.glslfx",
                 "usr/lib/usd/libraries/bxdf/standard_surface.mtlx"]
        files = list(service_tree_files(paths))
        self.assertEqual(files, ["/" + path for path in paths])
        for invalid in ("usr/lib/usd/libusd.dylib", "usr/lib/usd/libraries.bak/test.mtlx",
                        "usr/lib/usd/usd/../libusd.dylib"):
            with self.assertRaises(ValueError):
                list(service_tree_files([invalid]))
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            for path in paths:
                (root / path).parent.mkdir(parents=True, exist_ok=True)
            (root / paths[0]).write_bytes(b"existing")
            self.assertEqual(missing_files(root, files), {("OS", ""): set(paths[1:])})
            for path in paths[1:]:
                (root / path).touch()
            self.assertFalse(missing_files(root, files))
            self.assertEqual((root / paths[0]).read_bytes(), b"existing")

    def test_local_account_display_names(self):
        directory = "System/Library/PrivateFrameworks/AccountsUI.framework"
        paths = [f"{directory}/{name}" for name in (
            "Info.plist", "Localizable.loctable", "Localizable-Linwood.loctable")]
        self.assertEqual(list(service_tree_files(paths)), ["/" + path for path in paths])
        with self.assertRaises(ValueError):
            list(service_tree_files([directory + ".backup/Localizable.loctable"]))

    def test_keyboard_dictionaries_and_models(self):
        base = "System/Library/LinguisticData"
        files = [
            "en/US/hyphenation.dat", "RequiredAssets_en.bundle/Info.plist",
            "RequiredAssets_en.bundle/AssetData/Delta-en_US.idx",
            "RequiredAssets_zh.bundle/AssetData/PinyinToZhuyin.plist",
            "RequiredAssets_zh-Hans.bundle/AssetData/sys.dic",
            "RequiredAssets_zh-Hans.bundle/AssetData/syllable.dat",
            "RequiredAssets_zh-Hans.bundle/AssetData/syllablenew.lm/lm.dat",
        ]
        paths = [f"{base}/{name}" for name in files]
        self.assertEqual(list(service_tree_files(paths)), ["/" + path for path in paths])
        for invalid in ("en_US/other", "RequiredAssets_zh.bundle.old/data",
                        "RequiredAssets_zh-Hans.bundle/../other"):
            with self.assertRaises(ValueError):
                list(service_tree_files([f"{base}/{invalid}"]))

    def test_settings_pane_bundles(self):
        base = "System/Library/PrivateFrameworks/Settings"
        paths = [f"{base}/GeneralSettingsUI.framework/{name}" for name in
                 ("Info.plist", "Localizable.loctable", "ModelNames.loctable", "Assets.car")]
        paths.append(f"{base}/DisplayAndBrightnessSettings.framework/Classic-Standard-Dark~iphone.ca/main.caml")
        self.assertEqual(list(service_tree_files(paths)), ["/" + p for p in paths])
        for path in (f"{base}.backup/Info.plist", f"{base}/../Other.framework/Info.plist"):
            with self.assertRaises(ValueError):
                list(service_tree_files([path]))

    def test_notes_and_photos_metal_resources(self):
        pencil = "System/Library/Frameworks/PencilKit.framework"
        tungsten = "System/Library/PrivateFrameworks/Tungsten.framework"
        files = [f"{pencil}/default.metallib", f"{pencil}/SixChannelComposite.ci.metallib",
                 f"{pencil}/Assets.car", f"{tungsten}/default.metallib"]
        self.assertEqual(list(service_tree_files(files)), ["/" + path for path in files])
        for bad in [f"{pencil}.other/default.metallib", f"{tungsten}/../default.metallib"]:
            with self.assertRaises(ValueError):
                list(service_tree_files([bad]))

    def test_phone_suggestion_resources(self):
        directory = "System/Library/PrivateFrameworks/PeopleSuggester.framework"
        paths = [f"{directory}/{name}" for name in (
            "com.apple.PeopleSuggester.Config.Default.plist",
            "com.apple.PeopleSuggester.MessagesPinning.Config.plist",
            "com.apple.PeopleSuggester.ContactEmbedding.Features.plist", "vocab.plist",
            "ContactRankerModel.mlmodelc/model0/coremldata.bin")]
        self.assertEqual(list(service_tree_files(paths)), ["/" + path for path in paths])
        with self.assertRaises(ValueError):
            list(service_tree_files([directory + ".backup/vocab.plist"]))

    def test_safari_overlay(self):
        from unittest.mock import patch
        from phase5a_services import SAFARI_TREES
        paths = [
            "System/Library/PrivateFrameworks/MobileSafari.framework/ToolbarPresets/Default.sftoolbarpreset/Effects",
            "System/Library/PrivateFrameworks/SafariShared.framework/InspectorExtensionPromptPage.html",
            "System/Library/Frameworks/SafariServices.framework/fr.lproj/Localizable.strings",
            "System/Library/Frameworks/WebKit.framework/Assets.car",
        ]
        args = object()
        with patch("phase5a_services.os_listing", return_value=paths) as listing:
            files = set(safari_resources(args))
            listing.assert_called_once_with(args, SAFARI_TREES, "-list-files", volume="Cryptex1,SystemOS")
        for filename in ("ABAutoCompleteMappings.plist", "Localizable.loctable", "Assets.car"):
            self.assertIn(f"/System/Library/PrivateFrameworks/AutoFillUI.framework/{filename}", files)
        for path in paths:
            self.assertIn("/" + path, files)
            self.assertEqual(location("/" + path), ("OS", "", path))
        with patch("phase5a_services.os_listing", return_value=["System/Library/Other.framework/file"]):
            with self.assertRaises(ValueError):
                list(safari_resources(args))

    def test_trial_defaults(self):
        paths = ["System/Library/PrivateFrameworks/KRExperiments.framework/"
                 "default_factors_COREOS_GMPOWER_VM_TUNING_PAGE_SHORTAGE_THRESHOLDS.pb",
                 "System/Library/WRM/default_factors_WIRELESS_DATA_ANALYTICS_CELLULAR_PRODUCT_EXPERIMENTATION_INTERNAL_fbs.bin",
                 "System/Library/WirelessInsights/TrialAssets/default_factors_WIRELESS_DATA_ANALYTICS_ML_ATD_fbs.bin"]
        paths.extend([
            "System/Library/PrivateFrameworks/KRExperiments.framework/com.apple.coreos.sysperf.KRExperiments.Trial.Default.pb",
            "System/Library/PrivateFrameworks/KRExperiments.framework/KnownFactors.COREOS_FAST_PREWARMING.plist",
            "System/Library/WRM/WRM_CellPropertiesDB.momd/VersionInfo.plist",
            "System/Library/WirelessInsights/TrialAssets/WISPLMNBandwidthTableDefaultData.json"])
        self.assertEqual(list(service_tree_files(paths)), ["/" + path for path in paths])
        for invalid in ("System/Library/WRM2/default_factors_A.pb", "System/Library/WRM/../default_factors_A.pb",
                        "System/Library/WirelessInsights/TrialAssetsBackup/foo",
                        "System/Library/PrivateFrameworks/KRExperiments.framework.bak/file"):
            with self.assertRaises(ValueError):
                list(service_tree_files([invalid]))

    def test_service_configuration_trees(self):
        paths = ["System/Library/replicatord/clientDescriptors/com.apple.placeholdersyncservicesd.client.plist",
                 "System/Library/PerfPowerTelemetry/MetadataReports/com.apple.powerexperienced.metadata.plist",
                 "System/Library/RunningBoard/runningboardEntitlementsConfiguration.plist",
                 "System/Library/CoreServices/powerd.bundle/com.apple.powerd.assertiontimeouts.plist",
                 "System/Library/CoreServices/com.apple.launchservices.lsd.csdb",
                 "System/Library/CoreServices/XPCServices/ReportCrashService.xpc/ReportCrashService",
                 "System/Library/Frameworks/MediaToolbox.framework/D27/AVAssetExportPresets.plist",
                 "System/Library/Frameworks/MediaToolbox.framework/Default/AVExportBitRate.plist",
                 "System/Library/Trial/Defaults/config",
                 "System/Library/Trial/AllowedFactorsAndDefaults/config",
                 "System/Library/PrivateFrameworks/OSIntelligence.framework/"
                 "default_factors_COREOS_PREDICTION_INACTIVITY_fbs.bin",
                 "System/Library/PrivateFrameworks/PowerExperience.framework/Info.plist",
                 "System/Library/Trial/NamespaceDescriptors/NamespaceDescriptor.TERMINUS_COMPANION_APL.plist"]
        self.assertEqual(list(service_tree_files(paths)), ["/" + path for path in paths])
        for invalid in ("System/Library/Frameworks/MediaToolbox.framework/D270/AVExportBitRate.plist",
                        "System/Library/Trial/DefaultsBackup/config", "System/Library/replicatord2/file",
                        "System/Library/PrivateFrameworks/OSIntelligence.framework.old/file",
                        "System/Library/CoreServicesBackup/powerd.bundle/Info.plist",
                        "System/Library/PrivateFrameworks/PowerExperience.framework/../other",
                        "System/Library/Sandbox/Profiles/../../other"):
            with self.assertRaises(ValueError):
                list(service_tree_files([invalid]))

    def test_location_plugins_include_code_and_resources(self):
        root = "System/Library/LocationBundles/"
        paths = [root + name for name in ("MotionCalibration.bundle/MotionCalibration",
                                          "Emergency SOS.bundle/Info.plist",
                                          "Routine.bundle/_CodeSignature/CodeResources")]
        self.assertEqual(list(service_tree_files(paths)), ["/" + path for path in paths])
        with self.assertRaises(ValueError):
            list(service_tree_files(["System/Library/LocationBundlesOther/Routine.bundle/Info.plist"]))

    def test_audio_drivers_and_d27_device_tables(self):
        media = "System/Library/PrivateFrameworks/MediaExperience.framework/"
        drivers = "System/Library/Audio/Plug-Ins/HAL/OctaviaHalogen.driver/"
        paths = [media + "D27/ResourceList.plist", drivers + "OctaviaHalogen",
                 drivers + "_CodeSignature/CodeResources"]
        self.assertEqual(list(service_tree_files(paths)), ["/" + path for path in paths])
        for path in (media + "D270/ResourceList.plist", drivers + "../other"):
            with self.assertRaises(ValueError):
                list(service_tree_files([path]))

    def test_service_trees_preserve_nested_paths(self):
        paths = ["System/Library/SyncBundles/Apps.syncBundle/Apps",
                 "System/Library/UserEventPlugins/Event.plugin/_CodeSignature/CodeResources",
                 "System/Library/Accounts/Notification/A.bundle/Info.plist"]
        self.assertEqual(list(service_tree_files(paths)), ["/" + path for path in paths])
        for invalid in ("System/Library/SyncBundlesBackup/A", "System/Library/SyncBundles/../A",
                        "/System/Library/Accounts/file", "System/Library/SyncBundles/Apps.syncBundle/APPS"):
            with self.assertRaises(ValueError):
                list(service_tree_files(paths + [invalid]))

    def test_compiled_models_and_version_metadata(self):
        base = "System/Library/Frameworks"
        paths = ["FinanceKit.framework/Finance.momd/VersionInfo.plist",
                 "FinanceKit.framework/Finance.momd/21B-205.mom", "Foo.framework/Data.omo",
                 "Foo.framework/Migrate.cdm",
                 "MapsSuggestions.framework/default_factors_MAPS_SUGGESTIONS_fbs.bin"]
        self.assertEqual(list(framework_models(base, paths)), [f"/{base}/{path}" for path in paths])
        for invalid in ("A.framework/default_factors__fbs.bin", "A.framework/other_fbs.bin",
                        "A.framework/default_factors_A_fbs.bin.old", "A.framework/../data.mom", "A.framework/Info.plist", "A.bundle/X.mom",
                        "A.framework/X.momd/../test", "A.framework/X.momd/sub/file", "A.framework//file.mom"):
            with self.assertRaises(ValueError):
                list(framework_models(base, [invalid]))

    def test_framework_metadata_includes_weak_dependencies(self):
        base = "System/Library/Frameworks"
        names = ["PushKit.framework", "Other.bundle", "Helper.appex"]
        self.assertEqual(set(framework_metadata(base, names)), {
            f"/{base}/PushKit.framework/Info.plist",
            f"/{base}/PushKit.framework/_CodeSignature/CodeResources",
        })
        for invalid in ([".framework"], ["../Bad.framework"], ["C:Bad.framework"],
                        ["bad\\path.framework"], ["A.framework", "a.framework"]):
            with self.assertRaises(ValueError):
                list(framework_metadata(base, invalid))

    def test_versioned_iokit_metadata(self):
        base = "System/Library/Frameworks"
        version = f"/{base}/IOKit.framework/Versions/A"
        self.assertEqual(list(framework_metadata(base, ["IOKit.framework"])), [
            f"{version}/Resources/Info.plist", f"{version}/_CodeSignature/CodeResources",
        ])
        private = "System/Library/PrivateFrameworks"
        self.assertIn(f"/{private}/IOKit.framework/Info.plist",
                      framework_metadata(private, ["IOKit.framework"]))

    def test_driver_bundle_uses_declared_binary(self):
        info, = driver_plists(["Example.dext"])
        program = driver_executable(info, {"CFBundleExecutable": "Driver"})
        self.assertEqual(program, "/System/Library/DriverExtensions/Example.dext/Driver")
        self.assertEqual(set(resources(program)), {info, program.rsplit("/", 1)[0] + "/_CodeSignature/CodeResources"})
        for name in ("", "..", "../Other", "foo/bar", "C:driver", "dir\\child", None):
            with self.assertRaises(ValueError):
                driver_executable(info, {"CFBundleExecutable": name})
        for names in (["../Example.dext"], ["A.dext", "a.dext"], ["A.app"]):
            with self.assertRaises(ValueError):
                list(driver_plists(names))

    def test_launch_plists_follow_selected_entries(self):
        angel = "/System/Library/LaunchAngels/a.plist"
        nano = "/System/Library/NanoLaunchDaemons/b.plist"
        extension = "/System/Library/Other/c.plist"
        db = {"LaunchDaemons": {angel: {"Label": "a", "Program": "/bin/a"},
                                nano: {"Label": "b", "Program": "/bin/b"}},
              "AppExtensions": {extension: {"_executablePath": "/bin/c"}}}
        self.assertEqual(launch_plists(db, programs(db)), {angel, nano})
        self.assertEqual(launch_plists(db, programs(db, ["a"])), {angel})
        self.assertFalse(launch_plists(db, programs(db, extensions_only=True)))

    def test_early_helpers_match_device_and_build(self):
        paths = set(early_helpers("24C69", "D27AP"))
        self.assertEqual(len(paths), 11)
        self.assertIn("/usr/libexec/init_featureflags", paths)
        self.assertIn("/System/Library/PrivateFrameworks/MobileAccessoryUpdater.framework/Info.plist",
                      supporting_files(paths))
        self.assertEqual(list(early_helpers("other", "d27ap")), [])
        self.assertEqual(list(early_helpers("24C69", "other")), [])

    def test_framework_xpc_services_only_in_full_install(self):
        path = "/Library/F.framework/XPCServices/S.xpc/S"
        entry = {"_executablePath": path}
        db = {"LaunchDaemons": {"a": {"Label": "a", "Program": "/bin/a"}},
              "SystemLibraryTreeState": {"F": {"_serviceBundles": [entry, entry]},
                                         "G": {"_serviceBundles": []}}}
        self.assertEqual(list(programs(db)), [("a", "/bin/a"), ("F._serviceBundles[0]", path),
                                               ("F._serviceBundles[1]", path)])
        files = supporting_files({path})
        self.assertIn("/Library/F.framework/XPCServices/S.xpc/_CodeSignature/CodeResources", files)
        self.assertIn("/Library/F.framework/Info.plist", files)
        self.assertEqual(list(programs(db, daemons_only=True)), [("a", "/bin/a")])
        self.assertEqual(list(programs(db, ["a"])), [("a", "/bin/a")])
        self.assertEqual(list(programs(db, extensions_only=True)), [])

    def test_all_daemons_preserve_disabled_and_duplicate_programs(self):
        db = {"LaunchDaemons": {"a": {"Label": "a", "Program": "/bin/a", "Disabled": True},
                                "b": {"Label": "b", "ProgramArguments": ["/bin/a"]}},
              "AppExtensions": {"x": {"_executablePath": "/other"}}}
        self.assertEqual(list(programs(db, daemons_only=True)), [("a", "/bin/a"), ("b", "/bin/a")])
        with self.assertRaises(ValueError):
            list(programs(db, daemons_only=True, extensions_only=True))

    def test_extensions_include_removal_services_without_daemons(self):
        db = {"LaunchDaemons": {"d": {"Program": "/d"}},
              "AppExtensions": {"a": {"_executablePath": "/Photos.appex/Photos"}},
              "AppRemovalServices": {"b": {"_executablePath": "/Remove.xpc/Remove"}}}
        self.assertEqual(list(programs(db, extensions_only=True)),
                         [("a", "/Photos.appex/Photos"), ("b", "/Remove.xpc/Remove")])
        with self.assertRaises(ValueError):
            list(programs(db, ["d"], extensions_only=True))

    def test_selected_daemon_keeps_all_entries_and_excludes_extensions(self):
        db = {"LaunchDaemons": {
            "p": {"Label": "com.apple.powerd", "Program": "/powerd.bundle/powerd"},
            "q": {"Label": "com.apple.powerd", "ProgramArguments": ["/bin/q"]},
            "other": {"Label": "other", "Program": "/bin/other"}},
            "AppExtensions": {"a": {"_executablePath": "/bin/app"}}}
        jobs = list(programs(db, ["com.apple.powerd"]))
        self.assertEqual(jobs, [("p", "/powerd.bundle/powerd"), ("q", "/bin/q")])
        self.assertIn("/powerd.bundle/Info.plist", supporting_files({p for _, p in jobs}))
        with self.assertRaisesRegex(ValueError, "unknown.service"):
            list(programs(db, ["com.apple.powerd", "unknown.service"]))

    def test_homekit_metadata_for_fresh_volumes(self):
        bundle = "/System/Library/PrivateFrameworks/HomeKitDaemon.framework"
        config = f"{bundle}/plain-metadata.config"
        self.assertIn(config, supporting_files({f"{bundle}/Support/homed"}))
        self.assertNotIn(config, supporting_files({"/usr/libexec/homed"}))
        manifest = Path(__file__).with_name("phase5a.paths").read_text(encoding="utf-8")
        self.assertIn(config[1:], manifest.splitlines())

    def test_standalone_framework_mounts(self):
        private = "/System/Library/PrivateFrameworks"
        recovery = f"{private}/DeviceRecovery.framework/Support/devicerecoveryd"
        tts = f"{private}/SiriTTSTraining.framework/SiriTTSTrainingAgent"
        files = supporting_files({recovery, tts})
        brain = f"{private}/DeviceRecoveryBrainSupport.framework/DeviceRecoveryBrainSupport"
        self.assertIn("/System/Cryptexes/OS" + brain, files)
        self.assertNotIn(brain, files)
        self.assertIn(f"{private}/SiriTTSTraining.framework/SiriTTSTraining", files)
        self.assertEqual(supporting_files({"/usr/libexec/other"}), set())

    def test_bundle_metadata(self):
        self.assertEqual(list(resources("/usr/libexec/example")), [])
        self.assertEqual(list(resources("/A.framework/Support/service")),
                         ["/A.framework/Info.plist", "/A.framework/_CodeSignature/CodeResources"])
        self.assertEqual(len(list(resources("/A.app/PlugIns/B.appex/B"))), 4)

    def test_program_sources(self):
        db = {"LaunchDaemons": {"a": {"Program": "/bin/a", "ProgramArguments": ["a"]},
                                "b": {"ProgramArguments": ["/bin/b", "-f"]}},
              "AppExtensions": {"c": {"_executablePath": "/bin/c"}},
              "AppRemovalServices": {"d": {"_executablePath": "/bin/d"}}}
        self.assertEqual(list(programs(db)), [(x, "/bin/" + x) for x in "abcd"])

    def test_volumes(self):
        self.assertEqual(location("/usr/libexec/x"), ("OS", "", "usr/libexec/x"))
        for name, volume in (("App", "AppOS"), ("OS", "SystemOS")):
            prefix = "System/Cryptexes/" + name
            self.assertEqual(location(f"/{prefix}/usr/libexec/x"),
                             ("Cryptex1," + volume, prefix, "usr/libexec/x"))

    def test_invalid_paths(self):
        for path in (None, "", "bin/foo", "//share", "/../a", "/a/./b",
                     "/a\\b", "/C:/a", "/a\0b", "/a//b"):
            with self.subTest(path=path), self.assertRaises(ValueError):
                location(path)


if __name__ == "__main__":
    unittest.main()
