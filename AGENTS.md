# iOS System Mode

Use **Lite (iDroid)** for all System Mode work, including development, debugging, boot tests, performance comparisons and acceptance. Full service work is on hold until the user explicitly resumes it. Keep historical Full runs separate from Lite baselines.

Follow the [System Mode guide](docs/ios-system-mode.md). Select `idroid` explicitly when a tool accepts a service profile. Verify `serviceProfile` in the run report. GPU mode is independent of the service profile.

# Commit and push

After every commit, automatically push the current branch to its upstream without waiting for another request. For a new branch, set the upstream to the same branch name on origin. Leave the post-commit hook enabled and verify that the remote contains the commit. If the hook is absent or skips the push, run a normal Git push yourself.

If the push fails, check the remote state and retry when safe. Never force-push automatically. Report any unresolved failure and the local commit ID.
