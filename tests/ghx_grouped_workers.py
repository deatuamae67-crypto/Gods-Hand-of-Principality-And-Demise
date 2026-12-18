"""Verify the revision 8 scale writer's worker count is transparent to consumers."""
import filecmp
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def main(build):
    generate = build / "ghx-scale-generate"
    player = build / "ghx-paged-play"
    count = 1_000_003
    opts = [str(count), "--grouped", "--profile", "balanced", "--block-size", "1048576"]
    with tempfile.TemporaryDirectory() as output:
        root = Path(output)
        for workers in ("0", "5", "-1", "2x"):
            path = root / "invalid.ghx"
            p = subprocess.run([generate, path, *opts, "--workers", workers])
            assert p.returncode > 0 and not path.exists()
        archives = [root / "two.ghx", root / "four.ghx"]
        for path, workers in zip(archives, (2, 4)):
            record = json.loads(subprocess.check_output(
                [generate, path, *opts, "--construct-only", "--workers", str(workers)]))
            assert record["workers"] == workers and record["blocks"] > 4
            assert record["generated_notes"] == count and record["verified_notes"] == 0
            assert not record["valid"]
        assert filecmp.cmp(*archives, shallow=False)
        verified = json.loads(subprocess.check_output([generate, path, *opts, "--verify-existing"]))
        assert verified["verified_notes"] == count and verified["revision"] == 8
        assert verified["ordered_sha256"] == record["expected_ordered_sha256"]
        admitted = json.loads(subprocess.check_output([
            player, path, "--admission-only", "--max-notes", str(count),
            "--gameplay-index-bytes", "0", "--disk-sections", "--verify-ordinals",
            "--verify-timeline", "--verify-admission-digest"]))
        assert admitted["verified_notes"] == count and admitted["verified_ordinals"] == [0, count - 1]
        assert admitted["disk_backed"] and admitted["disk_sections"]
        print("Verified", count, "records in byte-identical archives with two and four workers")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
