#!/bin/sh
# The command line: output, messages and exit codes.
set -u
bin=$PWD/build/log-slice
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cd "$dir" || exit 1
failed=0

# expect CODE TEXT command...: checks the exit code and that the output contains TEXT.
expect() {
    code=$1 text=$2
    shift 2
    out=$("$@" 2>&1)
    got=$?
    case "$out" in *"$text"*) found=yes ;; *) found=no ;; esac
    if [ "$got" -ne "$code" ] || [ "$found" = no ]; then
        echo "FAILED: $* -> exit $got, expected $code with: $text"
        echo "$out" | head -5
        failed=1
    fi
}

printf '2031-03-03T09:00:0%dZ line %d\n' 1 1 2 2 3 3 > app.log
from=2031-03-03T09:00:02Z to=2031-03-03T09:00:03Z

expect 0 "line 2" "$bin" query app.log --from $from --to $to
expect 0 "full scan" "$bin" query app.log --from $from --to $to --stats
expect 0 "2 blocks" "$bin" index app.log --block 1
expect 0 "index, read" "$bin" query app.log --from $from --to $to --stats
expect 0 "full scan" "$bin" query app.log --from $from --to $to --stats --scan
expect 1 "" "$bin" query app.log --from 2031-03-04T00:00:00Z --to 2031-03-05T00:00:00Z

mv app.log app.log.1
echo "2031-03-03T09:00:02Z new" > app.log
expect 0 "because the log is shorter" "$bin" query app.log --from $from --to $to
expect 0 "line 2" "$bin" query app.log.1 app.log --from $from --to $to
printf '2031-03-03T09:00:02Z cut o' > cut.log
expect 0 "may be incomplete" "$bin" query cut.log --from $from --to $to

expect 2 "cannot open" "$bin" query missing.log --from $from --to $to
expect 2 "not a regular file" "$bin" index .
expect 2 "--from must be before" "$bin" query app.log --from $to --to $from
expect 2 "needs a time" "$bin" query app.log --from yesterday --to $to
expect 2 "needs a time" "$bin" query app.log --from "$from +05:00" --to $to
expect 2 "needs a time" "$bin" query app.log --from $from --to "2031-03-04 00:00:00Z nonsense"
expect 0 "line 2" "$bin" query app.log.1 --from "2031-03-03 09:00:02Z" --to $to
echo "2031-03-03T09:00:02 no zone" > zone.log
expect 2 "no line starts with a time" "$bin" query zone.log --from $from --to $to
expect 2 "line 2" "$bin" query zone.log app.log.1 --from $from --to $to
expect 2 "needs --from and --to" "$bin" query app.log --from $from
expect 2 "needs a value" "$bin" query app.log --from
expect 2 "unknown option" "$bin" index app.log --scan
expect 2 "number of bytes" "$bin" index app.log --block 0
expect 2 "usage" "$bin"
expect 0 "usage" "$bin" --help
if [ -e /dev/full ]; then
    expect 2 "cannot write" sh -c "'$bin' query app.log --from $from --to $to > /dev/full"
fi

[ "$failed" -eq 0 ] && echo "command line tests passed"
exit "$failed"
