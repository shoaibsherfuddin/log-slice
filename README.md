# log-slice

**Get the records between two moments out of a huge log, without reading the rest of it.**

```console
$ ./build/log-slice index service.log
service.log.lsx: 4093 blocks, 98296 index bytes for 268435471 log bytes, 125 ms, 2.9 MB peak memory

$ ./build/log-slice query service.log --from 2031-03-03T14:02:00Z --to 2031-03-03T14:02:00.050Z --stats
2031-03-03T14:02:00.005Z WARN  worker-09 request=84e29a82e3e1d82a cache miss in 533 ms
2031-03-03T14:02:00.033Z INFO  worker-15 request=c832614081f65874 retrying upstream in 784 ms
service.log: 2 records, index, read 140205 of 268435471 bytes, 0.4 ms, 1.8 MB peak memory
```

The index for 256 MB is 96 KB. It is only there to make queries faster: **if the index is missing, damaged or no longer fits the log, the whole file is read instead and the answer stays right.** One kind of edit can go unnoticed, see [Limits](#limits).

## Run it

You need a C++20 compiler and `make`, on macOS or Linux. There are no other dependencies.

```console
$ git clone https://github.com/shoaibsherfuddin/log-slice && cd log-slice
$ make
$ make build/make-log && ./build/make-log late 268435456 > build/service.log
$ ./build/log-slice index build/service.log
$ ./build/log-slice query build/service.log --from 2031-03-03T14:02:00Z --to 2031-03-03T14:03:00Z --stats
```

Lines must start with a time that has a zone, like `2031-03-03T14:02:00.005Z` or `2031-03-03 14:02:00+01:00`. Lines that do not, such as a stack trace, belong to the record above them. `--from` is included and `--to` is not. Several files can be given at once, for example a rotated log and the current one.

Like `grep`, it exits with 0 if it found something, 1 if not and 2 after an error. A log in which no line starts with such a time is an error too, because "nothing found" would be misleading. If only some lines have another format, they silently count as part of the record above.

## When is it worth it?

Median of 7 runs on a MacBook Air (M3), 256 MB of invented log for one day:

| Log | Query | Part read | Index | Full scan |
| --- | --- | --- | --- | --- |
| in order | one minute | 0.10% | **5.5 ms** | 119 ms |
| in order | one hour | 4.2% | **15 ms** | 126 ms |
| in order | whole day | 100% | 221 ms | 222 ms |
| 2% of lines up to 30 s late | one minute | 0.13% | **5.6 ms** | 119 ms |
| shuffled | one minute | 100% | 157 ms | 156 ms |
| 64 KB, in order | one minute | 100% | 3.3 ms | 3.3 ms |

- **For a single question, scanning wins.** Building the index takes 128 ms, more than one full scan. It pays off from the second narrow query.
- **For a shuffled log, the index never pays off** unless the period is not in the log at all. Every block covers the whole day, so every block is read.
- A query for everything, or on a small file, gains nothing.

Both ways used under 4 MB of memory. Each run is a new process and the file was already in the system's cache, which flatters scanning: from a slow disk, reading 0.1% would matter more. I did not measure that. `make bench` repeats all of it in about a minute and stops if the index, the scan and a separate text comparison ever disagree.

## How it works

The log is divided into blocks of about 64 KB that begin where a record begins. For each one the index stores three numbers: where it starts, its **earliest** time and its **latest** time. A query reads the blocks whose period overlaps the question and checks every line in them.

| Problem | What happens |
| --- | --- |
| Records out of order | A late record widens its block's period, so it is still found. An index of first times would miss it |
| Many records with the same time | Neighbouring blocks may share a time, and all of them are read |
| The log is still growing | The last block is never indexed. It and everything after it are read directly |
| The last record is cut off | It is printed as it is, with a warning. Once it is complete, the next query sees all of it |
| The log was rotated, truncated or edited | Size, modification time and a hash of the first and last 4 KB are compared. If they do not fit, the whole file is read and the reason is printed |
| The index is damaged | A checksum covers all of it. A bad or unreadable index is not used |

**Main tradeoff:** the index is sparse. It cannot say where in a block a record is, so finding one line means reading at least 64 KB. In return it is 0.04% of the log and quick to build.

## Limits

- If the middle of a log is edited **and** the log then grows, the change goes unnoticed, and a query with the index can miss the edited record. Use `--scan` or index again if a log may have been edited. Logs are normally only appended to.
- The hashes find accidents, not somebody who tampers with the index on purpose.
- Records come out in file order, not sorted by time.
- Compressed logs and times without a zone are not supported.
- The index is not extended when the log grows. Queries stay right but get slower until you run `index` again.

## Tests

```console
$ make test
```

The tests compare 3,000 random logs, which are out of order, cut off and growing, with a simple reference that only compares text. They also flip a bit in every byte of an index and check that it is refused each time. They run with the undefined behaviour sanitizer, and on Linux with the address sanitizer too. MIT license.
