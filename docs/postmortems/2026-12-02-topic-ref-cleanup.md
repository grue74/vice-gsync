# Topic ancestry after merged-branch cleanup

The main actionlint job passed its topic check at 15:42:25 UTC on December 2.
GitHub's repository activity records the `upstream/*` topic branches deleted
under the repository owner's account between 16:00:03 and 16:00:15 UTC. The
later Homebrew packaging job fetched with `--prune` and failed because the
checker required those remote-tracking refs to exist.

The packaging change only added a macOS artifact upload path. Its diff against
the passing main commit left checkout, `fetch-depth`, `check_topics` and the
checker unchanged. This disproved a packaging-induced checkout regression.
Merged commits remained reachable; the checker incorrectly treated temporary
branch names as permanent ancestry evidence.

`tools/check-fork-topics.py` validates recorded commit ancestry directly. It also
checks live topic refs when present, preserving detection of unmerged or
unrecorded topic tips. The isolated Git regression in
`ForkTopicsTests.test_recorded_topics_survive_remote_ref_pruning` failed with the
original checker before the fix. Separate regressions retain unmerged-record,
advanced-tip and duplicate-row rejection.

The exact command or session that performed the remote deletions is not
identified by the activity API.

References:
- [Passing main job](https://github.com/muhmi/vice-gsync/actions/runs/46916656671/job/143586421886)
- [Failing packaging job](https://github.com/muhmi/vice-gsync/actions/runs/46944953655/job/143690614335)
- [Repository branch-deletion activity](https://api.github.com/repos/muhmi/vice-gsync/activity?activity_type=branch_deletion&per_page=100)
