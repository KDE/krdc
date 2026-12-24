# Autotests

Unit tests for logic that can run without a real server, a display or a user. A test here has to
earn its place: it costs build time and maintenance on every later change.

## Rules

Reviewers reject tests that break these rules. Deleting a test that breaks them is a valid
change.

1. **Every test catches a plausible bug.** Before writing it, name the realistic mistake it
   catches: an off-by-one, malformed input accepted, a wrong fallback, a regression of bug X.
   If you can't name one, don't write the test.
2. **Prove it can fail.** Break the code under test (flip a condition, drop a check) and see
   the test fail, then restore the code. A regression test must fail without its fix. Name each
   row or function after the case it catches; add a one-line comment only when the name can't
   say which bug it is.
3. **No tautological tests.** The expected value must come from outside the code under test: a
   spec, a real file or behavior checked by hand. A test is tautological, and gets deleted, if
   it compares the code's output with itself, round-trips through the same code (write then
   read), expects back what a fake was told to send, asserts that a constant equals its
   definition, or builds the expected value with the code's own logic or tables.
4. **Don't test other people's code.** No tests of Qt, KDE Frameworks, FreeRDP,
   libvncclient or spice-glib behavior. No tests of trivial getters and setters, enum
   values, constants, default constructors, "not null" or that a signal exists.
5. **Test behavior through the public interface, not the code's structure.** Call what the app
   or another plugin calls (`RemoteViewFactory`, `RemoteConnection`, `RemoteView`, a plugin
   loaded with `KPluginFactory`), never internal helpers, private or protected members, or
   file-local functions. A test may subclass `RemoteConnection`, implementing its virtuals and
   setting its status as a plugin does, but the test drives it only through public calls. A
   connection works without a view, so only create one to test the view. Assert only the
   result the code decides: no golden files or snapshots of whole outputs, no checks of call
   order, private state or that a mock was called. Don't mock what can be used for real.
   Moving, renaming, splitting or merging code without changing behavior must not break a
   test.
6. **Each case once.** Put input variations in a QTest `_data` table, one row per distinct case
   (a boundary, malformed input, a fallback). Don't test the same case again through another
   caller. A row that another row already covers is padding: delete it. One sample of a
   real-world file may check several fields at once.
7. **Don't change production code to make it testable.** No moving or exporting functions for a
   test, friend declarations, `#ifdef` for tests, extra virtuals or members made public for
   tests. If behavior can't be reached through a public interface, test it in the krdc-test
   harness instead.
8. **Fast and deterministic.** No sleeps, outside network, or dependence on the date or the
   machine's screens, locale or settings. Behavior that needs the running app or a real server
   belongs in the krdc-test harness (`.agents/skills/krdc-test`).
   - The only servers allowed are the fake ones in this directory. They run in the test process
     on a loopback port the system picks: one per protocol, shared by its tests
     (`FakeRdpServer`).
   - Test what KRDC decides: what the server receives, or what KRDC does with what it sends.
     That a login or a frame gets through at all is the library's job (rule 4).
   - Wait for the event itself, never for a fixed time. A timeout may only fail a test.
   - Never touch the user's keychain, known hosts, certificates or config. A fake KWallet is
     allowed only on a private bus that the test starts itself and that can't activate services
     (`savedpasswordtest`).
   - A fake server only gets code that a test in the same change needs. A library that KRDC
     itself doesn't use is an optional dependency: without it, the test isn't built.
   - Fix or delete a test that fails now and then. Don't retry it.
9. **No tests of UI layout, wording or translations.**
10. **Fewer, sharper tests.** Not every change needs a test. Test count and coverage are not
    goals.

If a new test shows a real bug that the change doesn't fix, mark it `QEXPECT_FAIL` with a
one-line reason and report the bug.

## Writing a test

One `.cpp` per tested unit, added with `krdc_add_test` in `CMakeLists.txt`. Use
`QTEST_GUILESS_MAIN` unless the test needs widgets; ctest runs tests on the offscreen
platform. Guard tests of plugin code with `WITH_RDP`, `WITH_VNC` or `WITH_SPICE`. Load the
plugin by its build path with `KPluginFactory` and depend on its target, as `rdpfiletest` does:
a plugin search could pick up an installed one. For a test that connects to a fake server, start
from `rdpkeyboardtest`: its `main()` keeps the libraries away from the user's files and session bus.

## Building and running

```sh
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

To run one test function or row: `build/bin/rdpfiletest "loadConnectionFile:bare IPv6"`.
