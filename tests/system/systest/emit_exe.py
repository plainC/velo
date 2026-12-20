# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""`velo --emit-exe`: a .velo program built into a native executable (gitea
#1516). The executable must behave as the VM run of the same program: the
same stdout and exit status as `velo --quiet prog.velo args...`, and with
--print-result the same as `velo --quiet --print-result`. A fault or a
returned error half reports the same stderr line too (the program entry is
tests/system/codegen_driver.c, the one the parity harnesses link).

`velo --test --native` and `--both` (gitea #13 S1) build their runner the
same way, so their rows live here, behind the same compiler guard.
"""

import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

from . import common, msvc
from .common import (EXAMPLES_DIR, SYSTEM_TEST_DIR, TEXT_UTF8, _caged,
                     _mem_capped, run_capped, t)

# (program, its arguments, --print-result, compare stderr too)
CASES = [
    (EXAMPLES_DIR / "ack.velo", [], False, False),
    (EXAMPLES_DIR / "ack.velo", [], True, False),
    (EXAMPLES_DIR / "args_echo.velo", ["one", "two words", ""], False, False),
    (EXAMPLES_DIR / "sys.velo", ["x"], False, False),
    (EXAMPLES_DIR / "async_nested_domains.velo", [], False, False),
    (SYSTEM_TEST_DIR / "print_result_float.velo", [], True, False),
    (SYSTEM_TEST_DIR / "print_result_enum.velo", [], True, False),
    (SYSTEM_TEST_DIR / "entry_fault_distinct.velo", [], False, True),
    (SYSTEM_TEST_DIR / "entry_fallible_error_str.velo", [], False, True),
    # The program's own link rows reach the link line: -lopenblas on a CBLAS
    # build (the emitter's used-kernel bit), -lsqlite3 where it is installed.
    (EXAMPLES_DIR / "tensor_kernels.velo", [], False, False),
]

# A log line without its leading `[YYYY-MM-DD HH:MM:SS] ` timestamp.
_TIMESTAMP = re.compile(r"^\[\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\] ", re.M)


def _untimed(text):
    return _TIMESTAMP.sub("", text)


# `velo --test` fixtures the native rows write: a test the C backend declines
# (a tree past VELO_AST_RECURSIVE_DEPTH_MAX, the chain_native_declines rows'
# shape), a test that is not hermetic (the second backend's run sees the
# first's file), and a test that ends the whole run.
def _deep_expr():
    e = " + ".join(["1"] * 61)
    for _ in range(10):
        e = "-(" + e + ")" + " + 1" * 60
    return e


TEST_DECLINED_SRC = (
    '"""A test the C backend declines."""\n\n\n'
    "@test\ntask too_deep() -> None:\n"
    '    """Past the native depth bound."""\n'
    f"    assert {_deep_expr()} != 0\n\n\n"
    "@test\ntask plain() -> None:\n"
    '    """Lowers."""\n    assert 1 + 1 == 2\n')
TEST_ORDER_SRC = (
    '"""A test that is not hermetic."""\n\n\n'
    "@test\ntask first_run_only() -> None ! IoError:\n"
    '    """Passes only where no earlier run left its mark."""\n'
    '    with open("velo_test_mark.txt", "a") ! as f:\n'
    '        write(f, "x")\n'
    '    with open("velo_test_mark.txt") ! as g:\n'
    '        assert read(g) == "x"\n'
    "    return None\n")
# hash(12345) at PROCESS under seed 7, and at FAST: true only where the
# runner hashes as velo was told to (--hash-seed, --hash).
TEST_HASH_SEED_SRC = (
    '"""A test that reads the hash key."""\n\n\n'
    "@test\ntask seeded() -> None:\n"
    '    """Seed 7\'s value."""\n'
    "    assert hash(12345) == -6360124944548861040\n")
TEST_HASH_FAST_SRC = (
    '"""A test that reads the hash level."""\n\n\n'
    "@test\ntask unkeyed() -> None:\n"
    '    """FAST\'s value."""\n'
    "    assert hash(12345) == 2454886589211414944\n")
TEST_EXIT_SRC = (
    '"""A test that ends the whole run."""\n\n\n'
    "@test\ntask fine() -> None:\n"
    '    """Runs first."""\n    assert True\n\n\n'
    "@test\ntask quits() -> None:\n"
    '    """Exits the process."""\n    exit(3)\n\n\n'
    "@test\ntask never() -> None:\n"
    '    """Never reached."""\n    assert True\n')

# A test that sleeps: under virtual time (DEC-TEST-13) it costs nothing, and
# its ms are the time it asked for, the same on both backends.
TEST_VIRTUAL_SRC = (
    '"""Tests in virtual time."""\nimport time\n'
    "from datetime import monotonic_ns\n\n\n"
    "@test[deadline=120s]\ntask a_minute_passes() -> None:\n"
    '    """Sleeps a minute."""\n'
    "    t0 = monotonic_ns()\n    time.sleep(59s)\n    time.sleep(1000ms)\n"
    "    assert monotonic_ns() - t0 == 60000000000\n\n\n"
    "@test\ntask a_deadline_cuts_a_sleep() -> None:\n"
    '    """The Domain deadline is exact."""\n'
    "    t0 = monotonic_ns()\n"
    "    with Domain(250ms) as d:\n"
    "        spawn _nap() inside d\n"
    "    assert monotonic_ns() - t0 == 250000000\n\n\n"
    "task _nap() -> None:\n"
    '    """Longer than any test."""\n    time.sleep(3600s)\n')

# A timed recv (gitea #24, PT-S1) in virtual time: a miss waits exactly its
# timeout, a hit wakes at the send, a send due at the deadline instant loses
# to the deadline, and timeout=0 polls without parking.
TEST_TIMED_RECV_SRC = (
    '"""Timed recv in virtual time."""\n'
    "import time\n"
    "from datetime import monotonic_ns\n"
    "\n"
    "\n"
    "task _late(ch: Chan[int], d: int) -> None:\n"
    '    """Sends 7 after d ms."""\n'
    "    time.sleep(d)\n"
    "    send(ch, 7)\n"
    "\n"
    "\n"
    "@test\n"
    "task a_miss_waits_exactly_its_timeout() -> None:\n"
    '    """Nothing sent: TimeoutError after exactly 250 ms."""\n'
    "    ch: Chan[int] = Chan(1)\n"
    "    t0 = monotonic_ns()\n"
    "    r = recv(ch, timeout=250ms)\n"
    "    match r:\n"
    "        case TimeoutError(w):\n"
    "            assert w == 250\n"
    "        case v:\n"
    "            assert False\n"
    "    assert monotonic_ns() - t0 == 250000000\n"
    "\n"
    "\n"
    "@test\n"
    "task a_hit_wakes_at_the_send() -> None:\n"
    '    """A send at 40 ms ends a 100 ms wait at 40 ms."""\n'
    "    ch: Chan[int] = Chan(1)\n"
    "    t0 = monotonic_ns()\n"
    "    with Domain() as d:\n"
    "        spawn _late(ch, 40) inside d\n"
    "        r = recv(ch, timeout=100ms)\n"
    "        match r:\n"
    "            case TimeoutError(w):\n"
    "                assert False\n"
    "            case v:\n"
    "                assert v == 7\n"
    "    assert monotonic_ns() - t0 == 40000000\n"
    "\n"
    "\n"
    "@test\n"
    "task a_send_at_the_deadline_instant() -> None:\n"
    '    """A send due at the deadline instant: the recv times out first."""\n'
    "    ch: Chan[int] = Chan(1)\n"
    "    mut got = -1\n"
    "    with Domain() as d:\n"
    "        spawn _late(ch, 30) inside d\n"
    "        r = recv(ch, timeout=30ms)\n"
    "        match r:\n"
    "            case TimeoutError(w):\n"
    "                got = 0\n"
    "            case v:\n"
    "                got = v\n"
    "        assert got == 0\n"
    "        got = recv(ch)\n"
    "    assert got == 7\n"
    "\n"
    "\n"
    "@test\n"
    "task a_zero_timeout_polls() -> None:\n"
    '    """timeout=0 never parks."""\n'
    "    ch: Chan[int] = Chan(1)\n"
    "    t0 = monotonic_ns()\n"
    "    match recv(ch, timeout=0):\n"
    "        case TimeoutError(w):\n"
    "            assert w == 0\n"
    "        case v:\n"
    "            assert False\n"
    "    send(ch, 4)\n"
    "    match recv(ch, timeout=0):\n"
    "        case TimeoutError(w):\n"
    "            assert False\n"
    "        case v:\n"
    "            assert v == 4\n"
    "    assert monotonic_ns() - t0 == 0\n"
    "\n"
    "\n"
    "task _very_late(ch: Chan[int]) -> None:\n"
    '    """Sends 9 after 8 000 000 s, past the longest timeout."""\n'
    "    time.sleep(4000000s)\n"
    "    time.sleep(4000000s)\n"
    "    send(ch, 9)\n"
    "\n"
    "\n"
    "@test[deadline=None]\n"
    "task a_none_timeout_never_expires() -> None:\n"
    '    """An `int | None` timeout holding None waits past 2^32-1 ms."""\n'
    "    ch: Chan[int] = Chan(1)\n"
    "    t: int | None = None\n"
    "    t0 = monotonic_ns()\n"
    "    with Domain() as d:\n"
    "        spawn _very_late(ch) inside d\n"
    "        match recv(ch, timeout=t):\n"
    "            case TimeoutError(w):\n"
    "                assert False\n"
    "            case v:\n"
    "                assert v == 9\n"
    "    assert monotonic_ns() - t0 == 8000000000000000\n"
    "\n"
    "\n"
    "@test[deadline=None]\n"
    "task a_none_in_a_bounded_domain_waits_for_the_send() -> None:\n"
    '    """A None recv in a bounded Domain wakes at the send."""\n'
    "    ch: Chan[int] = Chan(1)\n"
    "    t0 = monotonic_ns()\n"
    "    with Domain(1000s) as d:\n"
    "        spawn _late(ch, 40000) inside d\n"
    "        match recv(ch, timeout=None):\n"
    "            case TimeoutError(w):\n"
    "                assert False\n"
    "            case v:\n"
    "                assert v == 7\n"
    "    assert monotonic_ns() - t0 == 40000000000\n")

# A timed ask in virtual time: a miss, a reply, a full channel (PT-S2).
TEST_TIMED_ASK_SRC = (
    '"""Timed ask in virtual time."""\n'
    "import time\n"
    "from datetime import monotonic_ns\n"
    "\n"
    "\n"
    "task _slow(inbox: Chan[int, int], d: int) -> None:\n"
    '    """Answers one call after d ms."""\n'
    "    v: int = recv(inbox)\n"
    "    time.sleep(d)\n"
    "    reply(inbox, v + 1)\n"
    "\n"
    "\n"
    "task _filler(inbox: Chan[int, int]) -> None:\n"
    '    """Posts the one call the channel holds and waits for its reply."""\n'
    "    r = ask(inbox, 0, timeout=1s)\n"
    "\n"
    "\n"
    "@test\n"
    "task a_miss_waits_exactly_its_timeout() -> None:\n"
    '    """Nobody answers: TimeoutError after exactly 250 ms."""\n'
    "    inbox: Chan[int, int] = Chan(1)\n"
    "    t0 = monotonic_ns()\n"
    "    match ask(inbox, 1, timeout=250ms):\n"
    "        case TimeoutError(w):\n"
    "            assert w == 250\n"
    "        case v:\n"
    "            assert False\n"
    "    assert monotonic_ns() - t0 == 250000000\n"
    "\n"
    "\n"
    "@test\n"
    "task a_reply_wakes_at_the_reply() -> None:\n"
    '    """A reply at 40 ms ends a 100 ms ask at 40 ms."""\n'
    "    inbox: Chan[int, int] = Chan(1)\n"
    "    t0 = monotonic_ns()\n"
    "    with Domain() as d:\n"
    "        spawn _slow(inbox, 40) inside d\n"
    "        match ask(inbox, 6, timeout=100ms):\n"
    "            case TimeoutError(w):\n"
    "                assert False\n"
    "            case v:\n"
    "                assert v == 7\n"
    "    assert monotonic_ns() - t0 == 40000000\n"
    "\n"
    "\n"
    "@test\n"
    "task a_full_channel_counts_against_the_deadline() -> None:\n"
    '    """A full bounded channel: the ask times out at 30 ms, never posted."""\n'
    "    inbox: Chan[int, int] = Chan(1)\n"
    "    t0 = monotonic_ns()\n"
    "    with Domain() as d:\n"
    "        spawn _filler(inbox) inside d\n"
    "        time.sleep(10ms)\n"
    "        match ask(inbox, 2, timeout=20ms):\n"
    "            case TimeoutError(w):\n"
    "                assert w == 20\n"
    "            case v:\n"
    "                assert False\n"
    "        assert monotonic_ns() - t0 == 30000000\n"
    "        assert len(inbox) == 1\n"
    "        c: int = recv(inbox)\n"
    "        reply(inbox, c)\n"
    "\n"
    "\n"
    "@test\n"
    "task a_bounded_domain_leaves_the_ask_its_own_deadline() -> None:\n"
    '    """In a Domain(1000s), a 20 ms ask ends at 20 ms on each wait."""\n'
    "    inbox: Chan[int, int] = Chan(1)\n"
    "    with Domain(1000s) as d:\n"
    "        t0 = monotonic_ns()\n"
    "        match ask(inbox, 1, timeout=20ms):\n"
    "            case TimeoutError(w):\n"
    "                assert w == 20\n"
    "            case v:\n"
    "                assert False\n"
    "        assert monotonic_ns() - t0 == 20000000\n"
    "        t1 = monotonic_ns()\n"
    "        match ask(inbox, 2, timeout=20ms):\n"
    "            case TimeoutError(w):\n"
    "                assert w == 20\n"
    "            case v:\n"
    "                assert False\n"
    "        assert monotonic_ns() - t1 == 20000000\n"
    "        c: int = recv(inbox)\n"
    "        reply(inbox, c)\n")

# The tag of a `client_request` is never a clock reading: a call cancelled at
# the instant it started leaves its reply behind, and the next call, at that
# same virtual instant, must skip it for its own.
TEST_HTTPCLIENT_SRC = (
    '"""Tests of httpclient\'s call tags."""\nimport time\n'
    "from httpclient import client_request, ClientCall, ClientReply\n"
    "from httpclient import ClientResponse, ClientError\n\n\n"
    "task _stub(calls: Chan[ClientCall], replies: Chan[ClientReply],"
    " n: int) -> None:\n"
    '    """Answers `n` calls, each `r<k>` a tenth of a second after it."""\n'
    "    mut k: int = 1\n"
    "    while k <= n:\n"
    "        call: ClientCall = recv(calls)\n"
    "        time.sleep(100ms)\n"
    '        resp = ClientResponse(200, "OK", [], "r" + str(k), False)\n'
    '        send(replies, ClientReply(resp, 0, "", call.id))\n'
    "        k += 1\n\n\n"
    "task _ask(calls: Chan[ClientCall], replies: Chan[ClientReply])"
    " -> str:\n"
    '    """The body of one GET, or its error message."""\n'
    '    r = client_request(calls, replies, "GET", "http://127.0.0.1:1/x")\n'
    "    match r:\n"
    "        case ClientError(msg, code):\n"
    "            return msg\n"
    "        case resp:\n"
    "            return resp.body\n\n\n"
    "task _scenario(calls: Chan[ClientCall], replies: Chan[ClientReply])"
    " -> str:\n"
    '    """One call cancelled at its own instant, then the next."""\n'
    "    with Domain() as e:\n"
    "        spawn _ask(calls, replies) inside e\n"
    "        time.sleep(0ms)\n"
    "        e.cancel()\n"
    "    return _ask(calls, replies)\n\n\n"
    "@test\ntask a_cancelled_call_does_not_answer_the_next() -> None:\n"
    '    """Two calls at one virtual instant, the first cancelled."""\n'
    "    calls: Chan[ClientCall] = Chan()\n"
    "    replies: Chan[ClientReply] = Chan()\n"
    "    mut got: str = \"\"\n"
    "    with Domain() as d:\n"
    "        spawn _stub(calls, replies, 2) inside d\n"
    "        h = spawn _scenario(calls, replies) inside d\n"
    "        got = await h\n"
    "    assert got == \"r2\"\n")

# Each test runs under a deadline (gitea #13 S4): `@test[deadline=]`'s, or
# 10 s. Virtual time makes each exact, and an overrun is a failure that names
# the bound at the test's line; a deadline inside a test is the test's own.
TEST_DEADLINE_SRC = (
    '"""Tests under a deadline."""\nimport time\n\n'
    "@test\ntask past_the_default() -> None:\n"
    '    """11 s is past the 10 s default."""\n    time.sleep(11s)\n\n\n'
    "@test\ntask inside_the_default() -> None:\n"
    '    """10 s is not past it."""\n    time.sleep(9999ms)\n\n\n'
    "@test[deadline=200ms]\ntask past_its_own() -> None:\n"
    '    """Its own bound."""\n    time.sleep(201ms)\n\n\n'
    "@test[deadline=None]\ntask unbounded() -> None:\n"
    '    """None is no deadline, as Domain(None) is."""\n    time.sleep(3600s)\n\n\n'
    "@test\ntask an_inner_deadline() -> None:\n"
    '    """An inner Domain\'s expiry is the test\'s own fault."""\n'
    "    with Domain(50ms, isolate=True) as d:\n"
    "        h = spawn _nap() inside d\n"
    "        r = await h ! TaskFault\n"
    "        match r:\n"
    "            case TaskFault(_, text, _, _, _):\n"
    "                assert False, text\n"
    "            case _:\n"
    "                pass\n\n\n"
    "task _nap() -> None:\n"
    '    """Longer than any bound."""\n    time.sleep(3600s)\n')

# A plain `await` of a child an inner Domain's deadline cancelled raises
# code 6 in the test at the await's line: the test's own fault, never its
# deadline (VM only: native declines this await shape).
TEST_DEADLINE_AWAIT_SRC = (
    '"""A test awaiting a child its own Domain cut."""\nimport time\n\n'
    "@test\ntask awaits_a_cut_child() -> None:\n"
    '    """The inner deadline faults the await."""\n'
    "    with Domain(50ms, isolate=True) as d:\n"
    "        h = spawn _nap() inside d\n"
    "        await h\n\n\n"
    "task _nap() -> None:\n"
    '    """Longer than the bound."""\n    time.sleep(3600s)\n')

# A sync call an inner Domain's deadline cuts faults the test at the call, as
# an awaited cut child does at its await, and the run goes on (gitea #1639).
TEST_DEADLINE_CALL_SRC = (
    '"""Tests whose sync call an inner deadline cuts."""\nimport time\n\n'
    "@test\ntask cuts_a_call() -> None:\n"
    '    """The inner deadline cuts the call."""\n'
    "    with Domain(50ms, isolate=True) as d:\n"
    "        _nap()\n\n\n"
    "@test\ntask cuts_in_a_helper() -> None:\n"
    '    """A helper\'s own Domain cuts its call."""\n    _helper()\n\n\n'
    "@test\ntask runs_after() -> None:\n"
    '    """The run goes on."""\n    assert 1 == 1\n\n\n'
    "task _helper() -> None:\n"
    '    """Cut inside."""\n'
    "    with Domain(70ms) as d:\n"
    "        _nap()\n\n\n"
    "task _nap() -> None:\n"
    '    """Longer than the bound."""\n    time.sleep(3600s)\n')

# Each test may name a memory budget per backend (gitea #13 S4, DEC-TEST-41,
# -42 (a)): `memory=` the native run's, `memory_vm=` the VM's, none by
# default. Spending it fails the test with the bound at its line; a nested
# join's fault that ends in the budget's text is the budget's too, and an
# inner Domain's own tighter budget is the test's own fault.
TEST_MEMORY_SRC = (
    '"""Tests under a memory budget."""\n\n\n'
    "@test[memory=2MB]\ntask native_bound() -> None:\n"
    '    """Spends 2MB natively; the VM run is unbounded."""\n'
    "    assert _grow(200000) == 200000\n\n\n"
    "@test[memory=2MB, memory_vm=2MB]\ntask both_bound() -> None:\n"
    '    """Spends the budget on both backends."""\n'
    "    assert _grow(200000) == 200000\n\n\n"
    "@test[memory_vm=2MB]\ntask via_a_child() -> None:\n"
    '    """A child in a plain inner Domain spends the VM budget."""\n'
    "    with Domain() as e:\n"
    "        spawn _grow(200000) inside e\n\n\n"
    "@test[memory=64MB, memory_vm=64MB]\ntask within() -> None:\n"
    '    """Fits."""\n    assert _grow(1000) == 1000\n\n\n'
    "@test[memory=64MB, memory_vm=64MB]\ntask inner_bound() -> None:\n"
    '    """An inner Domain\'s own budget is the test\'s fault."""\n'
    "    with Domain(memory=2MB) as e:\n"
    "        spawn _grow(200000) inside e\n\n\n"
    "task _grow(n: int) -> int:\n"
    '    """A dict of n entries."""\n'
    "    mut d: Dict[int, str] = {}\n"
    "    for i in range(n):\n"
    '        d[i] = str(i) + "abcdefghijklmnopqrstuvwxyz"\n'
    "    return len(d)\n")
TEST_MEMORY_MIX_SRC = (
    '"""A budget the two backends cross on different statements."""\n\n\n'
    "@test[memory=2MB, memory_vm=2MB]\ntask mix() -> None:\n"
    '    """Fills a list, then a dict."""\n'
    "    mut a: List[int] = []\n"
    "    for k in range(200000):\n"
    "        a.append(k)\n"
    "    mut d: Dict[int, int] = {}\n"
    "    for j in range(200000):\n"
    "        d[j] = j\n")
TEST_MEMORY_FLOOR_SRC = (
    '"""A budget under the floor."""\n\n\n'
    "@test[memory_vm=512KB]\ntask too_small() -> None:\n"
    '    """Refused."""\n    assert True\n')
# `velo --test` checks the `@facts` contracts of every selected module and
# its `x_test` (gitea #13 S3, DEC-TEST-43 (a)): each task's broken contract
# is one failing row `<module>.<task> @facts`, the same on both backends, and
# the tests still run; a contract that holds is no row, and a test the C
# backend declines costs no `native=True` (judged without the tests).
TEST_FACTS_SRC = (
    '"""Contracts checked with the tests."""\nimport time\n\n'
    "@facts[parks=0]\ntask parks_once() -> None:\n"
    '    """Parks."""\n    time.sleep(1ms)\n\n\n'
    "@facts[parks=0, uses=none, native=True, rewinds=True]\n"
    "task holds() -> int:\n"
    '    """Keeps its contract."""\n    return 1\n\n\n'
    "@facts[uses=none, fails=none]\n"
    "task reads() -> None ! IoError:\n"
    '    """Breaks two facts."""\n'
    '    with open("velo_no_such_file.txt") ! as f:\n'
    "        print(read(f))\n"
    "    return None\n\n\n"
    "struct Box:\n"
    '    """A box."""\n\n'
    "    n: int\n\n"
    "    @facts[parks=0]\n    def wait(self) -> None:\n"
    '        """Parks."""\n        time.sleep(1ms)\n\n\n'
    "@facts[native=False]\ntask claims_vm() -> int:\n"
    '    """Lowers."""\n    return 3\n\n\n'
    "@test\ntask holds_works() -> None:\n"
    '    """Runs beside the broken contracts."""\n'
    "    assert holds() == 1\n")
TEST_FACTS_TEST_SRC = (
    '"""Tests of fx."""\nimport time\nimport fx\n\n\n'
    "@facts[parks=0]\ntask _helper() -> None:\n"
    '    """A helper that parks."""\n    time.sleep(1ms)\n\n\n'
    "@test\ntask holds_too() -> None:\n"
    '    """Another test."""\n    assert fx.holds() == 1\n\n\n'
    "@test\ntask too_deep() -> None:\n"
    '    """Declined natively: no cost to fx.holds\' native=True."""\n'
    f"    assert {_deep_expr()} != 0\n")

# A module that does not load as a program (its `main` is no entry) is one
# failing row naming the first error; its tests still run.
TEST_FACTS_NO_ENTRY_SRC = (
    '"""A library whose main is no entry."""\n\n\n'
    "task main(n: int) -> str:\n"
    '    """Not an entry."""\n    return str(n)\n\n\n'
    "@facts[parks=0]\ntask quick() -> int:\n"
    '    """Holds."""\n    return 1\n\n\n'
    "@test\ntask runs() -> None:\n"
    '    """Still runs."""\n    assert main(2) == "2"\n')

# A library that imports its `main` is judged as it is: no `main` appended.
TEST_FACTS_BASE_SRC = (
    '"""Owns the entry."""\n\n\n'
    "task main() -> int:\n"
    '    """Entry."""\n    return 0\n')
TEST_FACTS_IMPORTS_MAIN_SRC = (
    '"""A library importing main."""\n\nfrom base import main\n\n\n'
    "@facts[parks=0]\ntask quick() -> int:\n"
    '    """Holds."""\n    return 1\n\n\n'
    "@test\ntask runs() -> None:\n"
    '    """Runs."""\n    assert quick() == 1\n')

# (name, the fixture (None: tests/system/fixtures/velo_test; else its module
# stem and source, or a list of them), the options after the path, stdout
# patterns, stderr patterns, exit status)
TEST_RUNNER_CASES = [
    # The runner lowers: every test runs natively with the VM's verdicts.
    ("native_human", None, ["--native"],
     [r"^wordfreq\.fold_strips_edges \.\.\. ok$",
      r"^wordfreq\.fold_fails_on_purpose \.\.\. FAIL$",
      r"wordfreq\.velo:27: ",
      r"^    left:  \"a\"$",
      r"^  returned the error #Missing$",
      r'^  returned the error IoError\("velo_test_no_such_file\.txt", \d+\)$',
      r"^3 failed, 2 passed \(5 tests, native, \d+ ms virtual\)$"],
     # The report names each failure; the runner's warning stays off stderr.
     [r"^noise from a test$", r"\A(?![\s\S]*contained child fault)"], 1),
    ("both_json", None, ["--both", "--json"],
     [r'^\{"test":"wordfreq\.fold_strips_edges","vm":"ok","native":"ok",'
      r'"ms":\d+\}$',
      r'^\{"test":"wordfreq\.fold_fails_on_purpose","vm":"fail",'
      r'"native":"fail","ms":\d+,"at":"[^"]*wordfreq\.velo:27"',
      r'^\{"summary":\{"tests":5,"failed":3,"diverged":0,"declined":0\}\}$'],
     [r"\A(?![\s\S]*--json has no effect)",
      r"\A(?![\s\S]*contained child fault)"], 1),
    # A declined test is reported with its --why-not-native line and does
    # not fail the run; the rest still run natively.
    ("native_declined", ("deep", TEST_DECLINED_SRC), ["--native"],
     [r"^deep\.too_deep \.\.\. declined$",
      r"^  decline: too_deep@5: an expression tree deeper than the native "
      r"backend walks",
      r"^deep\.plain \.\.\. ok$",
      r"^0 failed, 1 passed, 1 declined \(2 tests, native, \d+ ms virtual\)$"],
     [], 0),
    ("both_declined_json", ("deep", TEST_DECLINED_SRC), ["--both", "--json"],
     [r'^\{"test":"deep\.too_deep","vm":"ok","native":"declined","ms":\d+,'
      r'"native_why":"decline: too_deep@5: ',
      r'^\{"summary":\{"tests":2,"failed":0,"diverged":0,"declined":1\}\}$'],
     [], 0),
    # velo's hash settings reach the native runner: no divergence.
    ("both_hash_seed", ("seeded", TEST_HASH_SEED_SRC),
     ["--hash-seed=7", "--both"],
     [r"^seeded\.seeded \.\.\. ok$",
      r"^0 failed, 1 passed, 0 diverged \(1 tests, VM and native, "
      r"\d+ ms virtual\)$"],
     [], 0),
    ("both_hash_level", ("unkeyed", TEST_HASH_FAST_SRC),
     ["--hash=fast", "--both"],
     [r"^unkeyed\.unkeyed \.\.\. ok$",
      r"^0 failed, 1 passed, 0 diverged \(1 tests, VM and native, "
      r"\d+ ms virtual\)$"],
     [], 0),
    # The two backends disagree: reported as loudly as a failure.
    ("both_diverged", ("order", TEST_ORDER_SRC), ["--both"],
     [r"^order\.first_run_only \.\.\. DIVERGED$", r"^  vm: ok$",
      r"^  native: .*order\.velo:10: AssertionError$",
      r'^    left:  "xx"$',
      r"^0 failed, 0 passed, 1 diverged \(1 tests, VM and native, \d+ ms virtual\)$"],
     [], 1),
    # Virtual time: exact ms per test, equal on the two backends, and a
    # summary that says the ms are virtual.
    ("both_virtual_time", ("vt", TEST_VIRTUAL_SRC), ["--both", "--json"],
     [r'^\{"test":"vt\.a_minute_passes","vm":"ok","native":"ok",'
      r'"ms":60000\}$',
      r'^\{"test":"vt\.a_deadline_cuts_a_sleep","vm":"ok","native":"ok",'
      r'"ms":250\}$',
      r'^\{"summary":\{"tests":2,"failed":0,"diverged":0,"declined":0\}\}$'],
     [], 0),
    ("both_timed_recv", ("tr", TEST_TIMED_RECV_SRC), ["--both", "--json"],
     [r'^\{"test":"tr\.a_miss_waits_exactly_its_timeout","vm":"ok",'
      r'"native":"ok","ms":250\}$',
      r'^\{"test":"tr\.a_hit_wakes_at_the_send","vm":"ok","native":"ok",'
      r'"ms":40\}$',
      r'^\{"test":"tr\.a_send_at_the_deadline_instant","vm":"ok",'
      r'"native":"ok","ms":30\}$',
      r'^\{"test":"tr\.a_zero_timeout_polls","vm":"ok","native":"ok",'
      r'"ms":0\}$',
      r'^\{"test":"tr\.a_none_timeout_never_expires","vm":"ok",'
      r'"native":"ok","ms":8000000000\}$',
      r'^\{"test":"tr\.a_none_in_a_bounded_domain_waits_for_the_send",'
      r'"vm":"ok","native":"ok","ms":40000\}$',
      r'^\{"summary":\{"tests":6,"failed":0,"diverged":0,"declined":0\}\}$'],
     [], 0),
    ("both_timed_ask", ("ta", TEST_TIMED_ASK_SRC), ["--both", "--json"],
     [r'^\{"test":"ta\.a_miss_waits_exactly_its_timeout","vm":"ok",'
      r'"native":"ok","ms":250\}$',
      r'^\{"test":"ta\.a_reply_wakes_at_the_reply","vm":"ok",'
      r'"native":"ok","ms":40\}$',
      r'^\{"test":"ta\.a_full_channel_counts_against_the_deadline",'
      r'"vm":"ok","native":"ok","ms":30\}$',
      r'^\{"test":"ta\.a_bounded_domain_leaves_the_ask_its_own_deadline",'
      r'"vm":"ok","native":"ok","ms":40\}$',
      r'^\{"summary":\{"tests":4,"failed":0,"diverged":0,"declined":0\}\}$'],
     [], 0),
    ("vm_virtual_time", ("vt", TEST_VIRTUAL_SRC), [],
     [r"^0 failed, 2 passed \(2 tests, VM, 60250 ms virtual\)$"], [], 0),
    ("both_httpclient_call_tags", ("hc", TEST_HTTPCLIENT_SRC), ["--both"],
     [r"^hc\.a_cancelled_call_does_not_answer_the_next \.\.\. ok$",
      r"^0 failed, 1 passed, 0 diverged \(1 tests, VM and native, "
      r"\d+ ms virtual\)$"],
     [], 0),
    # A deadline overrun fails the test with the bound, at its line, exactly
    # where virtual time puts it, on both backends.
    ("both_deadline", ("dl", TEST_DEADLINE_SRC), ["--both"],
     [r"^dl\.past_the_default \.\.\. FAIL$",
      r"^  .*dl\.velo:5: the test's deadline 10s expired$",
      r"^dl\.inside_the_default \.\.\. ok$",
      r"^dl\.past_its_own \.\.\. FAIL$",
      r"^  .*dl\.velo:17: the test's deadline 200ms expired$",
      r"^dl\.unbounded \.\.\. ok$",
      r"^dl\.an_inner_deadline \.\.\. FAIL$",
      r"^  .*dl\.velo:36: AssertionError: the Domain's deadline expired$",
      r"^3 failed, 2 passed, 0 diverged \(5 tests, VM and native, "
      r"3620249 ms virtual\)$"],
     [], 1),
    ("vm_deadline_json", ("dl", TEST_DEADLINE_SRC), ["--json"],
     [r'^\{"test":"dl\.past_the_default","vm":"fail","ms":10000,'
      r'"at":"[^"]*dl\.velo:5","text":"the test\'s deadline 10s expired"',
      r'^\{"test":"dl\.past_its_own","vm":"fail","ms":200,'],
     [], 1),
    ("vm_inner_deadline_await", ("dla", TEST_DEADLINE_AWAIT_SRC), ["--json"],
     [r'^\{"test":"dla\.awaits_a_cut_child","vm":"fail","ms":50,'
      r'"at":"[^"]*dla\.velo:9","text":"awaited task failed"\}$'],
     [], 1),
    # A sync call an inner deadline cuts fails only its test, at the call.
    ("both_deadline_call", ("dlc", TEST_DEADLINE_CALL_SRC), ["--both"],
     [r"^dlc\.cuts_a_call \.\.\. FAIL$",
      r"^  .*dlc\.velo:8: the Domain's deadline expired$",
      r"^dlc\.cuts_in_a_helper \.\.\. FAIL$",
      r"^  .*dlc\.velo:26: the Domain's deadline expired$",
      r"^dlc\.runs_after \.\.\. ok$",
      r"^2 failed, 1 passed, 0 diverged \(3 tests, VM and native, "
      r"120 ms virtual\)$"],
     [], 1),
    # A memory budget binds only the backend it names.
    ("vm_memory", ("mb", TEST_MEMORY_SRC), [],
     [r"^mb\.native_bound \.\.\. ok$",
      r"^mb\.both_bound \.\.\. FAIL$",
      r"^  .*mb\.velo:11: the test's memory budget 2MB is spent "
      r"\(allocation at line 40, in the module that allocated\)$",
      r"^mb\.via_a_child \.\.\. FAIL$",
      r"^  .*mb\.velo:17: the test's memory budget 2MB is spent$",
      r"^mb\.within \.\.\. ok$",
      r"^mb\.inner_bound \.\.\. FAIL$",
      r"^  .*mb\.velo:32: a spawned task failed: _grow \(spawned at line "
      r"33\): the Domain's memory budget \(2 MB\) is spent$",
      r"^3 failed, 2 passed \(5 tests, VM, \d+ ms virtual\)$"],
     [], 1),
    ("native_memory", ("mb", TEST_MEMORY_SRC), ["--native"],
     [r"^mb\.native_bound \.\.\. FAIL$",
      r"^  .*mb\.velo:5: the test's memory budget 2MB is spent "
      r"\(allocation at line 40, in the module that allocated\)$",
      r"^mb\.both_bound \.\.\. FAIL$",
      r"^  .*mb\.velo:11: the test's memory budget 2MB is spent "
      r"\(allocation at line 40, in the module that allocated\)$",
      r"^mb\.via_a_child \.\.\. ok$",
      r"^mb\.within \.\.\. ok$",
      r"^mb\.inner_bound \.\.\. FAIL$",
      r"^  .*mb\.velo:32: a spawned task failed: _grow \(spawned at line "
      r"33\): the Domain's memory budget \(2 MB\) is spent$",
      r"^3 failed, 2 passed \(5 tests, native, \d+ ms virtual\)$"],
     [], 1),
    ("both_memory_json", ("mb", TEST_MEMORY_SRC), ["--both", "--json"],
     [r'^\{"test":"mb\.native_bound","vm":"ok","native":"fail","ms":\d+,'
      r'"diverged":true,"native_at":"[^"]*mb\.velo:5","native_text":'
      r'"the test\'s memory budget 2MB is spent"\}$',
      r'^\{"test":"mb\.both_bound","vm":"fail","native":"fail","ms":\d+,'
      r'"at":"[^"]*mb\.velo:11","text":"the test\'s memory budget 2MB is '
      r'spent"\}$',
      r'^\{"test":"mb\.via_a_child","vm":"fail","native":"ok","ms":\d+,'
      r'"at":"[^"]*mb\.velo:17","text":"the test\'s memory budget 2MB is '
      r'spent","diverged":true\}$',
      r'^\{"test":"mb\.within","vm":"ok","native":"ok","ms":\d+\}$',
      r'^\{"test":"mb\.inner_bound","vm":"fail","native":"fail","ms":\d+,'
      r'"at":"[^"]*mb\.velo:32","text":"a spawned task failed: ',
      r'^\{"summary":\{"tests":5,"failed":2,"diverged":2,"declined":0\}\}$'],
     [], 1),
    # --both compares the two backends' records, so the raw allocation line
    # (which the backends report differently) stays out of them.
    ("both_memory_mixed", ("mx", TEST_MEMORY_MIX_SRC), ["--both"],
     [r"^mx\.mix \.\.\. FAIL$",
      r"^  .*mx\.velo:5: the test's memory budget 2MB is spent$",
      r"^1 failed, 0 passed, 0 diverged \(1 tests, VM and native, "
      r"\d+ ms virtual\)$"],
     [], 1),
    ("memory_floor_refused", ("mbf", TEST_MEMORY_FLOOR_SRC), ["--both"],
     [],
     [r"mbf\.velo:4:17: error: '@test\[memory_vm=512KB\]' on 'too_small': "
      r"a memory budget is a size literal of at least 1MB, or 0 "
      r"\(unbounded\)$"],
     1),
    # Each broken `@facts` contract is a failing row; the tests still run.
    ("vm_facts", [("fx", TEST_FACTS_SRC), ("fx_test", TEST_FACTS_TEST_SRC)],
     [],
     [r"\A(?![\s\S]*holds @facts)",
      r"^fx\.holds_works \.\.\. ok$",
      r"^fx_test\.holds_too \.\.\. ok$",
      r"^fx\.parks_once @facts \.\.\. FAIL$",
      r"^  .*fx\.velo:4: @facts\[parks=0\] does not hold for 'parks_once': "
      r"it parks 1 time: 7:5 sleep$",
      r"^fx\.reads @facts \.\.\. FAIL$",
      r"^  .*fx\.velo:16: @facts\[fails=none\] does not hold for 'reads': "
      r"it can fail with IoError$",
      r"^  @facts\[uses=none\] does not hold for 'reads': it reaches fs$",
      r"^fx\.Box\.wait @facts \.\.\. FAIL$",
      r"^  .*fx\.velo:29: @facts\[parks=0\] does not hold for 'Box\.wait': "
      r"it parks 1 time: 32:9 sleep$",
      r"^fx\.claims_vm @facts \.\.\. FAIL$",
      r"^  .*fx\.velo:35: @facts\[native=False\] does not hold for "
      r"'claims_vm': the C backend lowers it$",
      r"^fx_test\._helper @facts \.\.\. FAIL$",
      r"^  .*fx_test\.velo:6: @facts\[parks=0\] does not hold for "
      r"'_helper': it parks 1 time: 9:5 sleep$",
      r"^5 failed, 3 passed \(8 tests, VM, \d+ ms virtual\)$"],
     [], 1),
    ("both_facts_json",
     [("fx", TEST_FACTS_SRC), ("fx_test", TEST_FACTS_TEST_SRC)],
     ["--both", "--json"],
     [r'^\{"test":"fx\.parks_once @facts","vm":"fail","native":"fail",'
      r'"ms":0,"at":"[^"]*fx\.velo:4","text":"@facts\[parks=0\] does not '
      r"hold for 'parks_once': it parks 1 time: 7:5 sleep\"\}$",
      r'^\{"test":"fx\.holds_works","vm":"ok","native":"ok","ms":\d+\}$',
      r'^\{"test":"fx_test\.too_deep","vm":"ok","native":"declined",',
      r'^\{"summary":\{"tests":8,"failed":5,"diverged":0,"declined":1\}\}$'],
     [], 1),
    ("facts_no_entry", ("nm", TEST_FACTS_NO_ENTRY_SRC), [],
     [r"^nm\.runs \.\.\. ok$",
      r"^nm\.@facts \.\.\. FAIL$",
      r"^  .*nm\.velo:1: the contracts could not be checked: .*nm\.velo:4: "
      r"the entry 'main' takes no parameters",
      r"^1 failed, 1 passed \(2 tests, VM, \d+ ms virtual\)$"],
     [], 1),
    ("facts_imported_main",
     [("base", TEST_FACTS_BASE_SRC), ("lib", TEST_FACTS_IMPORTS_MAIN_SRC)], [],
     [r"\A(?![\s\S]*@facts)", r"^lib\.runs \.\.\. ok$",
      r"^0 failed, 1 passed \(1 tests, VM, \d+ ms virtual\)$"],
     [], 0),
    # --only picks tests: no contract is checked.
    ("only_skips_facts",
     [("fx", TEST_FACTS_SRC), ("fx_test", TEST_FACTS_TEST_SRC)],
     ["--only", "holds_works"],
     [r"\A(?![\s\S]*@facts)",
      r"^0 failed, 1 passed \(1 tests, VM, \d+ ms virtual\)$"],
     [], 0),
    ("list_no_facts",
     [("fx", TEST_FACTS_SRC), ("fx_test", TEST_FACTS_TEST_SRC)], ["--list"],
     [r"\Afx\.holds_works\nfx_test\.holds_too\nfx_test\.too_deep\n\Z"],
     [], 0),
    # A test that exits ends the native run too, and is named.
    ("native_run_ended", ("quits", TEST_EXIT_SRC), ["--native"],
     [r"^quits\.fine \.\.\. ok$", r"^quits\.quits \.\.\. FAIL$",
      r"^2 failed, 1 passed \(3 tests, native, \d+ ms virtual\)$"],
     [r"^velo: --test: quits\.quits ended the run natively: exit status 3$"],
     1),
    # Under --both the VM's exit does not reach the native build after it.
    ("both_run_ended", ("quits", TEST_EXIT_SRC), ["--both"],
     [r"^quits\.fine \.\.\. ok$", r"^quits\.quits \.\.\. FAIL$",
      r"^2 failed, 1 passed, 0 diverged \(3 tests, VM and native, \d+ ms virtual\)$"],
     [r"^velo: --test: quits\.quits ended the run: ",
      r"^velo: --test: quits\.quits ended the run natively: exit status 3$"],
     1),
]

# Cases whose link row names an optional system library.
NEEDS_SQLITE3 = [(EXAMPLES_DIR / "sqlite3.velo", [], False, False)]


def _exe_name(stem):
    return stem + (".exe" if common.TARGET_WINDOWS else "")


def run_emit_exe_tests(binary_path, cc, have_sqlite3):
    """Build each CASES program with --emit-exe, run it, and diff it against
    the VM; then the option's own arms (the default output name, an
    environment VELO_OUTPUT ignored, a missing compiler, a refused mix with
    --emit-c)."""
    env = dict(os.environ)
    if common.TARGET_WINDOWS:
        if not msvc.enabled():
            print("⏭️  emit-exe tests skipped (needs a POSIX or an MSVC "
                  "build)")
            return 0
        env = msvc.environment()
        if env is None:
            print("⏭️  emit-exe tests skipped (no MSVC compiler: set "
                  "VELO_CC, CC or VELO_VCVARS, or run from a Developer "
                  "prompt)")
            return 0
        # The toolchain's package directories (vcpkg's), where a program's
        # --link-libs rows live, through cl's and link's own variables: a
        # directory with a space cannot ride a whitespace-split CFLAGS.
        env = dict(env)
        for var, dirs in (("INCLUDE", msvc.EXTRA_INCLUDE),
                          ("LIB", msvc.EXTRA_LIBDIRS)):
            key = next((k for k in env if k.upper() == var), var)
            env[key] = os.pathsep.join(list(dirs) + [env.get(key, "")])
    elif cc:
        # The compiler the runtime archives were built with.
        env["VELO_CC"] = cc
    env.pop("VELO_OUTPUT", None)
    # The builds run in a temp cwd, so a relative binary path is resolved here.
    binary_path = os.path.abspath(binary_path)
    failures = 0

    def report(name, ok, detail=""):
        nonlocal failures
        print(("✅" if ok else "❌") + f" emit_exe_{name}")
        if not ok:
            failures += 1
            print(f"   {detail}")

    def velo(args, cwd, extra_env=None):
        e = dict(env)
        e.update(extra_env or {})
        return run_capped(_caged([binary_path] + args), cwd=cwd, env=e,
                          timeout=t(300), **TEXT_UTF8, **_mem_capped())

    tmp = Path(tempfile.mkdtemp(prefix="velo_emit_exe_"))
    try:
        cases = CASES + (NEEDS_SQLITE3 if have_sqlite3 else [])
        for i, (prog, args, print_result, cmp_err) in enumerate(cases):
            name = prog.stem + ("_print_result" if print_result else "")
            exe = tmp / _exe_name(f"case{i}")
            flags = ["--print-result"] if print_result else []
            b = velo(["--quiet", "--emit-exe"] + flags
                     + ["-o", str(exe), str(prog)], tmp)
            if b.returncode != 0 or not exe.is_file():
                report(name, False, f"build rc={b.returncode}; stderr tail: "
                       f"{b.stderr[-400:]}")
                continue
            n = run_capped(_caged([str(exe)] + args), cwd=tmp, env=env,
                           timeout=t(120), **TEXT_UTF8, **_mem_capped())
            v = velo(["--quiet"] + flags + [str(prog)] + args, tmp)
            ok = (n.stdout == v.stdout and n.returncode == v.returncode
                  and (not cmp_err or n.stderr == v.stderr))
            report(name, ok,
                   f"exe rc={n.returncode} vm rc={v.returncode}\n"
                   f"   exe stdout {n.stdout[-200:]!r}\n"
                   f"   vm  stdout {v.stdout[-200:]!r}\n"
                   f"   exe stderr {n.stderr[-200:]!r}\n"
                   f"   vm  stderr {v.stderr[-200:]!r}")

        # A Domain memory budget's documented VM gap (gitea #22): the same
        # program faults natively and completes on the VM, one row per
        # backend. If the VM starts counting strings, the VM row fails and
        # docs/domain-memory-budget-design.md 4.7 changes with it.
        prog = SYSTEM_TEST_DIR / "domain_memory_strings.velo"
        exe = tmp / _exe_name("memgap")
        b = velo(["--quiet", "--emit-exe", "-o", str(exe), str(prog)], tmp)
        n = (run_capped(_caged([str(exe)]), cwd=tmp, env=env, timeout=t(120),
                        **TEXT_UTF8, **_mem_capped())
             if b.returncode == 0 and exe.is_file() else None)
        want = "fault 5 the Domain's memory budget (1 MB) is spent\n"
        report("domain_memory_strings_native",
               n is not None and n.stdout == want and n.returncode == 0,
               f"build rc={b.returncode}; exe "
               f"{(n.returncode, n.stdout[-200:]) if n else None!r}")
        v = velo(["--quiet", str(prog)], tmp)
        report("domain_memory_strings_vm",
               v.stdout == "ok 100000\n" and v.returncode == 0,
               f"vm rc={v.returncode} stdout {v.stdout[-200:]!r}")

        # gitea #2140: a macro-minted task name holding C text (an #include
        # and a constructor making ./PWNED) is refused by both backends:
        # no executable, nothing run at build or at start, the same error.
        prog = SYSTEM_TEST_DIR / "macro_name_injection.velo"
        exe = tmp / _exe_name("inject")
        b = velo(["--quiet", "--emit-exe", "-o", str(exe), str(prog)], tmp)
        if exe.is_file():
            run_capped(_caged([str(exe)]), cwd=tmp, env=env, timeout=t(120),
                       **TEXT_UTF8, **_mem_capped())
        v = velo(["--quiet", str(prog)], tmp)
        want = "a TaskDecl's name 'evil(void);?#include <sy' is not one " \
               "identifier"
        report("macro_name_injection_refused",
               b.returncode != 0 and not exe.is_file()
               and want in b.stderr and v.returncode != 0
               and want in v.stderr and not (tmp / "PWNED").exists(),
               f"build rc={b.returncode} vm rc={v.returncode} "
               f"PWNED={(tmp / 'PWNED').exists()}\n"
               f"   build stderr {b.stderr[-300:]!r}\n"
               f"   vm stderr {v.stderr[-300:]!r}")

        # A contained child fault (Domain(isolate=True), gitea #1656) logs one
        # WARN line from the executable as from `velo --quiet`: the same line
        # past the timestamp. Under VELO_LOG_LEVEL=error neither prints it.
        prog = SYSTEM_TEST_DIR / "child_fault_contained.velo"
        exe = tmp / _exe_name("contained")
        b = velo(["--quiet", "--emit-exe", "-o", str(exe), str(prog)], tmp)
        built = b.returncode == 0 and exe.is_file()
        warn = (r"^\[WARN\] \[[^]]*\] contained child fault: child "
                r"\(spawned at line 20\): division by zero$")
        for level in (None, "error"):
            lenv = {k: v for k, v in env.items()
                    if k not in ("VELO_LOG_LEVEL", "VELO_LOG_FILE")}
            if level is not None:
                lenv["VELO_LOG_LEVEL"] = level
            n = (run_capped(_caged([str(exe)]), cwd=tmp, env=lenv,
                            timeout=t(120), **TEXT_UTF8, **_mem_capped())
                 if built else None)
            vm_flags = ["--quiet"] if level is None else []
            v = run_capped(_caged([binary_path] + vm_flags + [str(prog)]),
                           cwd=tmp, env=lenv, timeout=t(300), **TEXT_UTF8,
                           **_mem_capped())
            n_err = _untimed(n.stderr) if n else None
            v_err = _untimed(v.stderr)
            seen = n_err is not None and re.search(warn, n_err, re.M)
            ok = (n is not None and n.returncode == 0 and v.returncode == 0
                  and n.stdout == v.stdout == "done\n" and n_err == v_err
                  and (bool(seen) if level is None else not seen))
            report("contained_fault_log" + (f"_{level}" if level else ""), ok,
                   f"build rc={b.returncode}; exe "
                   f"{(n.returncode, n.stderr[-300:]) if n else None!r}; "
                   f"vm {(v.returncode, v.stderr[-300:])!r}")

        # The default log level is warning on both backends: a two-core run
        # logs its INFO boot line only under info (the flag or
        # VELO_LOG_LEVEL), natively and on the VM alike.
        prog = tmp / "log_default.velo"
        prog.write_text('"""Logs."""\n\ntask main() -> int:\n'
                        '    """Runs."""\n    return 0\n', encoding="utf-8")
        exe = tmp / _exe_name("logdefault")
        b = velo(["--emit-exe", "-o", str(exe), str(prog)], tmp)
        built = b.returncode == 0 and exe.is_file()
        boot = "lang cluster: booted 2 cores"
        for level in (None, "info"):
            lenv = {k: v for k, v in env.items()
                    if k not in ("VELO_LOG_LEVEL", "VELO_LOG_FILE")}
            lenv["VELO_CORES"] = "2"
            if level is not None:
                lenv["VELO_LOG_LEVEL"] = level
            n = (run_capped(_caged([str(exe)]), cwd=tmp, env=lenv,
                            timeout=t(120), **TEXT_UTF8, **_mem_capped())
                 if built else None)
            vm_flags = [] if level is None else ["--log-level", level]
            v = run_capped(_caged([binary_path, "--cores", "2"] + vm_flags
                                  + [str(prog)]),
                           cwd=tmp, env=lenv, timeout=t(300), **TEXT_UTF8,
                           **_mem_capped())
            ok = n is not None and n.returncode == 0 and v.returncode == 0
            for r in ((n, v) if ok else ()):
                ok = ok and (boot in r.stderr if level else
                             "[INFO]" not in r.stderr)
            report("log_level_" + (level or "default"), ok,
                   f"build rc={b.returncode}; exe "
                   f"{(n.returncode, n.stderr[-300:]) if n else None!r}; "
                   f"vm {(v.returncode, v.stderr[-300:])!r}")

        # Virtual time (gitea #13 S5): the VM under --virtual-time and the
        # executable under VELO_VIRTUAL_TIME print the same exact instants,
        # each run on one core whatever was asked (DEC-TEST-38). Without the
        # jump this program sleeps 77 s and hits the row clock; without the
        # real-wait advance it hangs beside its parked accept.
        prog = SYSTEM_TEST_DIR / "virtual_time.velo"
        exe = tmp / _exe_name("vtime")
        want = ("2000-01-01T00:00:00\nslept 59000\ntimeout 60500\n"
                "deadline 65500\nexpired 6 67500\n"
                "beside a real wait 67800\nticks 40 77800\n"
                "2000-01-01T00:01:17.800000\n")
        b = velo(["--quiet", "--emit-exe", "-o", str(exe), str(prog)], tmp)
        venv = dict(env)
        venv.update({"VELO_VIRTUAL_TIME": "1", "VELO_CORES": "2"})
        try:
            n = (run_capped(_caged([str(exe)]), cwd=tmp, env=venv,
                            timeout=t(30), **TEXT_UTF8, **_mem_capped())
                 if b.returncode == 0 and exe.is_file() else None)
        except subprocess.TimeoutExpired:
            n = None  # real time: the jump did not happen
        report("virtual_time_native",
               n is not None and n.stdout == want and n.returncode == 0
               and "virtual time runs the program on one core" in n.stderr,
               f"build rc={b.returncode}; exe "
               f"{(n.returncode, n.stdout[-300:], n.stderr[-200:]) if n else None!r}")
        try:
            v = run_capped(_caged([binary_path, "--quiet", "--virtual-time",
                                   "--cores", "2", str(prog)]),
                           cwd=tmp, env=env, timeout=t(30), **TEXT_UTF8,
                           **_mem_capped())
        except subprocess.TimeoutExpired:
            v = subprocess.CompletedProcess([], -1, "", "timed out")
        report("virtual_time_vm",
               v.stdout == want and v.returncode == 0
               and "--virtual-time runs the program on one core" in v.stderr,
               f"vm rc={v.returncode} stdout {v.stdout[-300:]!r} "
               f"stderr {v.stderr[-200:]!r}")

        # No -o: the program's stem in the cwd. VELO_OUTPUT is never read.
        d = tmp / "default"
        d.mkdir()
        stray = tmp / _exe_name("stray")
        b = velo(["--quiet", "--emit-exe", str(EXAMPLES_DIR / "ack.velo")], d,
                 {"VELO_OUTPUT": str(stray)})
        report("default_output",
               b.returncode == 0 and (d / _exe_name("ack")).is_file()
               and not stray.exists(),
               f"rc={b.returncode}; files {sorted(os.listdir(d))}; "
               f"stderr tail: {b.stderr[-300:]}")

        b = velo(["--quiet", "--emit-exe", "-o", str(tmp / "nocc"),
                  str(EXAMPLES_DIR / "ack.velo")], tmp,
                 {"VELO_CC": "velo-no-such-cc"})
        report("missing_compiler_fails",
               b.returncode == 1 and "not found" in b.stderr,
               f"rc={b.returncode}; stderr tail: {b.stderr[-300:]}")

        for i, (name, src, opts, out_pats, err_pats, want_rc) in enumerate(
                TEST_RUNNER_CASES):
            if src is None:
                path = SYSTEM_TEST_DIR / "fixtures" / "velo_test"
            else:
                path = tmp / f"test_fx{i}"
                path.mkdir()
                for stem, text in src if isinstance(src, list) else [src]:
                    (path / f"{stem}.velo").write_text(text, encoding="utf-8")
            cwd = tmp / f"test_cwd{i}"
            cwd.mkdir()
            r = velo(["--quiet", "--test", str(path)] + opts, cwd)
            missing = [p for p in out_pats if not re.search(p, r.stdout, re.M)]
            missing += [p for p in err_pats
                        if not re.search(p, r.stderr, re.M)]
            report(f"test_{name}", r.returncode == want_rc and not missing,
                   f"rc={r.returncode}; missing={missing}; stdout tail: "
                   f"{r.stdout[-400:]!r}; stderr tail: {r.stderr[-300:]!r}")

        # --both with a native runner that cannot build: the VM's rows stay
        # and the build failure is its own failing row (gitea #1570).
        r = velo(["--quiet", "--test", str(SYSTEM_TEST_DIR / "fixtures"
                                           / "velo_test"), "--both"], tmp,
                 {"VELO_CC": "velo-no-such-cc"})
        want = [r"^wordfreq\.fold_strips_edges \.\.\. ok \(native: declined\)$",
                r"^wordfreq\.fold_fails_on_purpose \.\.\. FAIL",
                r"^native\.build \.\.\. FAIL$",
                r"the native runner did not build",
                r"^4 failed, 2 passed, 0 diverged, 5 declined "]
        missing = [p for p in want if not re.search(p, r.stdout, re.M)]
        report("test_both_native_build_fails",
               r.returncode == 1 and not missing,
               f"rc={r.returncode}; missing={missing}; stdout tail: "
               f"{r.stdout[-600:]!r}; stderr tail: {r.stderr[-300:]!r}")

        # A test the C backend declines alone keeps its own reason when the
        # rest then fails to build.
        d = tmp / "both_build_deep"
        d.mkdir()
        (d / "deep.velo").write_text(TEST_DECLINED_SRC, encoding="utf-8")
        r = velo(["--quiet", "--test", str(d), "--both"], tmp,
                 {"VELO_CC": "velo-no-such-cc"})
        want = [r"^deep\.too_deep \.\.\. ok \(native: declined\)$",
                r"^  native: decline: too_deep@5: ",
                r"^native\.build \.\.\. FAIL$"]
        missing = [p for p in want if not re.search(p, r.stdout, re.M)]
        report("test_both_build_fails_keeps_decline",
               r.returncode == 1 and not missing,
               f"rc={r.returncode}; missing={missing}; stdout tail: "
               f"{r.stdout[-600:]!r}")

        b = velo(["--quiet", "--emit-exe", "--emit-c",
                  str(EXAMPLES_DIR / "ack.velo")], tmp)
        report("refuses_emit_c",
               b.returncode == 1 and "--emit-exe" in b.stderr
               and b.stdout == "",
               f"rc={b.returncode}; stderr tail: {b.stderr[-300:]}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return 1 if failures else 0
