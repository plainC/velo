# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The shared-collection benchmark's tables (gitea #1031).

Reads the rows.txt bench/shared_coll/run.sh wrote (each line the run's
context as key=value fields, a `|`, then the program's own row) and prints
report.md on stdout. Best-of-N per row: the highest throughput, the lowest
latency and RSS; the spread is (best - worst) / best over the trials.
Nothing here judges a number.
"""

import argparse
import os
import sys
from collections import defaultdict


def parse(path):
    rows = []
    fails = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("FAIL "):
                fails.append(line[5:])
                continue
            if " | " not in line:
                continue
            ctx, row = line.split(" | ", 1)
            kv = {}
            for tok in ctx.split():
                if "=" in tok:
                    k, v = tok.split("=", 1)
                    kv[k] = v
            parts = row.split()
            kv["row"] = parts[0]
            for tok in parts[1:]:
                if "=" in tok:
                    k, v = tok.split("=", 1)
                    kv["r." + k] = v
            rows.append(kv)
    return rows, fails


def num(v):
    try:
        return int(v)
    except (TypeError, ValueError):
        return None


def best_spread(vals, higher_is_better=True):
    vals = [v for v in vals if v is not None and v >= 0]
    if not vals:
        return None, None
    best = max(vals) if higher_is_better else min(vals)
    worst = min(vals) if higher_is_better else max(vals)
    spread = abs(best - worst) / best * 100 if best else 0.0
    return best, spread


def mops(kops_vals):
    best, spread = best_spread(kops_vals)
    if best is None:
        return "-"
    if len([v for v in kops_vals if v is not None]) > 1:
        return f"{best / 1000:.2f} ±{spread:.0f}%"
    return f"{best / 1000:.2f}"


def order(vals, ref):
    return sorted(vals, key=lambda v: (ref.index(v) if v in ref else len(ref), v))


SETS = ["seq", "rand", "dense", "enum", "str"]
MIXES = ["100", "99", "90", "50"]
KINDS = ["get", "in_hit", "in_miss", "set", "add", "del", "ins", "batch"]


def speed_tables(rows, out):
    tput = defaultdict(list)  # (be, set, mix, S, contender) -> [kops]
    active = defaultdict(set)
    for r in rows:
        if r.get("part") != "speed" or r["row"] != "TPUT":
            continue
        key = (r["backend"], r["set"], r["mix"], r["S"], r["contender"])
        tput[key].append(num(r.get("r.kops")))
        active[key].add(r.get("active", "?"))
    if not tput:
        return
    out.append("## Speed (Mops/s, best of the trials ± spread)\n")
    out.append(
        "W = S client tasks, one per scheduler. `served` is the served Dict "
        "(every op one message to its owner task, gitea #1189), `sv/sh` it "
        "over the shared Dict; `ratio` is the shared Dict "
        "over the best control (owner or batching owner) at the same S; "
        "`active` counts the schedulers whose slice time reached a tenth of "
        "the busiest one's in the shared Dict run (VELO_SCHEDSTATS). The "
        "floor rows are one task: a local `Dict` and a `shared Dict`.\n")
    for be in order({k[0] for k in tput}, ["native", "vm"]):
        for st in order({k[1] for k in tput if k[0] == be}, SETS):
            out.append(f"### {be}, {st} keys\n")
            out.append("| mix | S | shared Dict | served | sv/sh | owner | "
                       "batch (B=64) | ratio | active |")
            out.append("|---|---|---|---|---|---|---|---|---|")
            for mix in order({k[2] for k in tput if k[:2] == (be, st)}, MIXES):
                for fl in ("floor", "floor_shared"):
                    v = tput.get((be, st, mix, "1", fl))
                    if v:
                        name = "Dict floor" if fl == "floor" else "shared Dict floor"
                        out.append(f"| {mix} | {name} | {mops(v)} | | | | | | |")
                ss = sorted({k[3] for k in tput if k[:3] == (be, st, mix)
                             and k[4] in ("shared", "served", "owner", "batch")},
                            key=lambda x: int(x))
                for s in ss:
                    sh = tput.get((be, st, mix, s, "shared"), [])
                    sv = tput.get((be, st, mix, s, "served"), [])
                    ow = tput.get((be, st, mix, s, "owner"), [])
                    ba = tput.get((be, st, mix, s, "batch"), [])
                    sb, _ = best_spread(sh)
                    ctl = [x for x in (best_spread(ow)[0], best_spread(ba)[0])
                           if x is not None]
                    ratio = f"{sb / max(ctl):.1f}x" if sb and ctl and max(ctl) else "-"
                    vb, _ = best_spread(sv)
                    svsh = f"{vb / sb:.2f}x" if vb and sb else "-"
                    act = ",".join(sorted(active.get((be, st, mix, s, "shared"), {"-"})))
                    out.append(f"| {mix} | {s} | {mops(sh)} | {mops(sv)} | "
                               f"{svsh} | {mops(ow)} | {mops(ba)} | {ratio} | "
                               f"{act} |")
            out.append("")


def latency_tables(rows, out):
    lat = defaultdict(lambda: ([], []))  # (be,set,mix,S,cont,kind) -> p50s, p99s
    clock = defaultdict(list)
    for r in rows:
        if r.get("part") != "speed":
            continue
        if r["row"] == "CLOCK":
            clock[r["backend"]].append(num(r.get("r.p50")))
        if r["row"] != "LAT":
            continue
        key = (r["backend"], r["set"], r["mix"], r["S"], r["contender"],
               r.get("r.kind"))
        lat[key][0].append(num(r.get("r.p50")))
        lat[key][1].append(num(r.get("r.p99")))
    if not lat:
        return
    out.append("## Latency (ns, p50 / p99, the lowest over the trials)\n")
    clk = ", ".join(f"{be} {best_spread(v, False)[0]} ns"
                    for be, v in sorted(clock.items()))
    out.append(
        "Every op of the timed phase is bracketed by a `monotonic_ns()` pair, "
        f"so each value includes one pair's cost (p50 of a bare pair: {clk}). "
        "The histogram's buckets are 4 ns wide below 16 us. `batch` is one "
        "batching-owner round trip of 64 ops. del/ins exist only for the "
        "int and str key sets (an enum task owns no key to delete).\n")
    for be in order({k[0] for k in lat}, ["native", "vm"]):
        for mix in order({k[2] for k in lat if k[0] == be}, MIXES):
            out.append(f"### {be}, mix {mix}\n")
            out.append("| keys | contender | S | " + " | ".join(KINDS) + " |")
            out.append("|---|---|---|" + "---|" * len(KINDS))
            combos = sorted({(k[1], k[4], k[3]) for k in lat if k[0] == be and k[2] == mix},
                            key=lambda c: (SETS.index(c[0]) if c[0] in SETS else 9,
                                           ["floor", "floor_shared", "shared",
                                            "served", "owner",
                                            "batch"].index(c[1]),
                                           int(c[2])))
            for st, cont, s in combos:
                cells = []
                for kind in KINDS:
                    p50s, p99s = lat.get((be, st, mix, s, cont, kind), ([], []))
                    a = best_spread(p50s, False)[0]
                    b = best_spread(p99s, False)[0]
                    cells.append("-" if a is None else f"{a} / {b}")
                out.append(f"| {st} | {cont} | {s} | " + " | ".join(cells) + " |")
            out.append("")


def mem_tables(rows, out):
    mem = defaultdict(list)
    for r in rows:
        if r.get("part") == "mem" and r["row"] == "MEM":
            mem[(r["backend"], r["set"], r.get("r.n"), r["contender"])].append(r)
    if not mem:
        return
    out.append("## Memory (one task builds n keys, then deletes them; RSS)\n")
    out.append(
        "RSS in MiB from /proc/self/statm: `built` after the build, `drained` "
        "right after deleting every key, `settled` after a further 50 ms "
        "park; `peak` is VmHWM. bytes/key is (built - base) / n. The lowest "
        "over the trials.\n")
    out.append("| backend | keys | n | collection | bytes/key | vs control | base | built | drained | settled | peak |")
    out.append("|---|---|---|---|---|---|---|---|---|---|---|")
    names = {"mem_dict": "Dict", "mem_shared": "shared Dict",
             "mem_set": "Set", "mem_sharedset": "shared Set"}
    control = {"mem_shared": "mem_dict", "mem_sharedset": "mem_set"}

    def low(rs, field):
        return best_spread([num(r.get("r." + field)) for r in rs], False)[0]

    groups = sorted({k[:3] for k in mem},
                    key=lambda g: (["native", "vm"].index(g[0]) if g[0] in ("native", "vm") else 9,
                                   SETS.index(g[1]) if g[1] in SETS else 9,
                                   -(num(g[2]) or 0)))
    for be, st, n in groups:
        for c in ("mem_dict", "mem_shared", "mem_set", "mem_sharedset"):
            rs = mem.get((be, st, n, c))
            if not rs:
                continue
            bpk = low(rs, "bytes_per_key")
            vs = ""
            if c in control and mem.get((be, st, n, control[c])):
                cb = low(mem[(be, st, n, control[c])], "bytes_per_key")
                if cb:
                    vs = f"{bpk / cb:.2f}x"

            def mib(field):
                v = low(rs, field)
                return "-" if v is None else f"{v / 1024:.1f}"

            drained = mib("drained_kb") if rs[0].get("drain") == "1" else "-"
            out.append(f"| {be} | {st} | {n} | {names[c]} | "
                       f"{bpk} | {vs} | {mib('base_kb')} | {mib('built_kb')} | "
                       f"{drained} | {mib('settled_kb')} | {mib('peak_kb')} |")
    out.append("")


def gc_tables(rows, out):
    phase = defaultdict(list)
    churn = defaultdict(list)
    for r in rows:
        if r.get("part") != "gc":
            continue
        key = (r["backend"], r["churn"], r["yield"])
        if r["row"] == "GCPHASE":
            phase[key + (r.get("r.phase"),)].append(r)
        elif r["row"] == "GCCHURN":
            churn[key].append(r)
    if not churn:
        return
    out.append("## GC effect (shared Dict readers while churn tasks rewrite it)\n")
    out.append(
        "Phases: 0 readers alone, 1 readers + churn, 2 readers alone, 3 "
        "churn again, 4 readers alone. Read latency is one `d[k]` (ns); "
        "`block p99` is the slowest 1% of 1024-read blocks (us), which "
        "holds the reader's yields and any reclaim its scheduler runs there. "
        "RSS (MiB) is the sampler's last reading in each phase: a limbo "
        "that is reclaimed and reused stays flat in phase 3; one that is "
        "not climbs again; `-` is a phase the sampler took no sample in (it "
        "was stranded behind a task that never yields). yield 0 runs the "
        "readers' and churners' loops without a `coop` yield, so their "
        "schedulers report no quiescent state while they run. The best "
        "trial (lowest RSS at the end).\n")
    out.append("| backend | churn | yield | churn Mops/s | phase | read Mops/s | p50 | p99 | block p99 (us) | RSS end (MiB) |")
    out.append("|---|---|---|---|---|---|---|---|---|---|")
    for key in sorted(churn):
        rs = churn[key]
        def end_rss(r):
            v = num(r.get("r.rss_end4_kb"))
            return v if v is not None and v >= 0 else float("inf")

        bestr = min(rs, key=end_rss)
        trial = bestr.get("trial")
        ck = num(bestr.get("r.kops")) or 0
        for ph in range(5):
            prs = [r for r in phase.get(key + (str(ph),), []) if r.get("trial") == trial]
            if not prs:
                continue
            p = prs[0]
            rss = num(bestr.get(f"r.rss_end{ph}_kb"))
            bp99 = num(p.get("r.block_p99"))
            out.append(
                f"| {key[0]} | {key[1]} | {key[2]} | {ck / 1000:.2f} | {ph} | "
                f"{(num(p.get('r.kops')) or 0) / 1000:.2f} | {p.get('r.p50')} | "
                f"{p.get('r.p99')} | {'-' if bp99 is None else bp99 // 1000} | "
                f"{'-' if rss is None or rss < 0 else f'{rss / 1024:.1f}'} |")
    out.append("")


def txn_tables(rows, out):
    hot = defaultdict(list)   # (be, S, contender) -> [kblocks]
    slow = defaultdict(list)  # (be, shape, S) -> [(kblocks, slow ns/block)]
    for r in rows:
        if r.get("part") != "txn" or r["row"] != "TXN":
            continue
        if r.get("shape") == "hot":
            hot[(r["backend"], r["S"], r["contender"])].append(
                num(r.get("r.kblocks")))
        else:
            sb = num(r.get("r.slow_blocks")) or 0
            sn = num(r.get("r.slow_ns"))
            per = sn // sb if sn is not None and sb > 0 else None
            slow[(r["backend"], r["shape"], r["S"])].append(
                (num(r.get("r.kblocks")), per))
    if not hot and not slow:
        return
    out.append("## Transaction blocks (bench_txn.velo)\n")
    out.append(
        "W = S tasks. `hot`: every block reads 8 of 16 hot keys and "
        "increments the other 8; Mblocks/s for the blocks, the owner task "
        "running each block on its Dict (one round trip per block) and the "
        "batching owner (B=64 blocks per request). `fair` / `long`: one task "
        "runs 64-read or 10^4-read blocks among W-1 one-read-one-write ones; "
        "Mblocks/s for all of them and the wide task's own µs per block.\n")
    if hot:
        out.append("| backend | S | blocks | owner | batch (B=64) |")
        out.append("|---|---|---|---|---|")
        for be, s in sorted({k[:2] for k in hot},
                            key=lambda k: (k[0], int(k[1]))):
            out.append(f"| {be} | {s} | {mops(hot.get((be, s, 'txn'), []))} | "
                       f"{mops(hot.get((be, s, 'owner'), []))} | "
                       f"{mops(hot.get((be, s, 'batch'), []))} |")
        out.append("")
    if slow:
        out.append("| backend | shape | S | all blocks | wide µs/block |")
        out.append("|---|---|---|---|---|")
        for key in sorted(slow, key=lambda k: (k[0], k[1], int(k[2]))):
            v = slow[key]
            per, _ = best_spread([p for _, p in v], higher_is_better=False)
            us = f"{per / 1000:.1f}" if per is not None else "-"
            out.append(f"| {key[0]} | {key[1]} | {key[2]} | "
                       f"{mops([k for k, _ in v])} | {us} |")
        out.append("")


def smallbank_tables(rows, out):
    cells = defaultdict(list)  # (be, S, type) -> [(ktps, done, rolled back)]
    for r in rows:
        if r.get("part") != "smallbank" or r["row"] != "SMB":
            continue
        cells[(r["backend"], r["S"], r.get("r.type"))].append(
            (num(r.get("r.ktps")), num(r.get("r.done")),
             num(r.get("r.rolled_back"))))
    if not cells:
        return
    names = ["balance", "deposit_checking", "transact_savings", "amalgamate",
             "write_check", "send_payment"]
    out.append("## SmallBank (bench_smallbank.velo)\n")
    out.append(
        "T = S terminals running the OLTP-Bench mix (15% each, SendPayment 25%) on one "
        "`shared Dict[int, int]`, 1000 customers, 90% of the picks on the "
        "first 10. Committed transactions per second for each type (k/s, best "
        "of the trials) over the phase's wall time, so the columns follow the "
        "mix; `rolled back` (first trial) is the share of the issued transactions that "
        "rolled back (TransactSavings below zero, SendPayment short of "
        "funds). The program checks money conservation, the write-check rule "
        "and the balance snapshot exactly and exits 1 on a violation; how "
        "often a body re-ran is not visible to a velo program.\n")
    out.append("| backend | T | " + " | ".join(n.replace("_", " ") for n in names)
               + " | total | rolled back |")
    out.append("|---|---|" + "---|" * (len(names) + 2))
    for be, sc in sorted({k[:2] for k in cells},
                         key=lambda k: (k[0], int(k[1]))):
        cols = []
        for n in names + ["total"]:
            v = cells.get((be, sc, n), [])
            best, _ = best_spread([k for k, _, _ in v])
            cols.append("-" if best is None else str(best))
        tot = cells.get((be, sc, "total"), [])
        share = "-"
        if tot and tot[0][1] is not None and tot[0][2] is not None:
            issued = tot[0][1] + tot[0][2]
            share = f"{100 * tot[0][2] / issued:.0f}%" if issued else "-"
        out.append(f"| {be} | {sc} | " + " | ".join(cols) + f" | {share} |")
    out.append("")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rows", required=True)
    ap.add_argument("--profile", default="report")
    ap.add_argument("--build-dir", default="")
    ap.add_argument("--load-end", default="unknown")
    ap.add_argument("--preamble", default="")
    a = ap.parse_args()
    rows, fails = parse(a.rows)
    out = ["<!-- SPDX-License-Identifier: CC-BY-4.0 -->",
           "<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->",
           "# Shared collections through the language (bench/shared_coll)\n"]
    if a.preamble and os.path.exists(a.preamble):
        with open(a.preamble, encoding="utf-8", errors="replace") as f:
            out.append(f.read())
    loads = [r.get("load1") for r in rows if r.get("load1")]
    lv = []
    for v in loads:
        try:
            lv.append(float(v))
        except ValueError:
            pass
    if lv:
        out.append(f"Profile `{a.profile}`, build `{a.build_dir}`. 1-minute load at "
                   f"run start: min {min(lv):.2f}, max {max(lv):.2f}; at the end "
                   f"{a.load_end}. A row measured above load 1 is not an idle-box "
                   "number.\n")
    speed_tables(rows, out)
    latency_tables(rows, out)
    mem_tables(rows, out)
    gc_tables(rows, out)
    txn_tables(rows, out)
    smallbank_tables(rows, out)
    if fails:
        out.append("## Failures\n")
        for f in fails:
            out.append(f"- {f}")
        out.append("")
    sys.stdout.write("\n".join(out) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
