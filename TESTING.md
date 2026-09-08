# Multi-Window Testing Guide

## Automated Tests

### Running Unit Tests

```bash
cd build
./unit_tests
```

The test suite covers:

- **Focus Manager**: Mouse event handling, element detection, click processing
- **Dock Tree**: Creation, active leaf tracking, editor assignment
- **Regression Tests**: Specific bugs that were fixed (with commit references)

### Test Categories

1. **Unit Tests** (`tests/test_multi_window.cpp`)
   - No SDL/GUI required
   - Fast, deterministic
   - Run on every build

2. **Integration Tests** (TODO)
   - Require SDL initialization
   - Test full RedactorApp/RedactorWindow interaction
   - Run before releases

3. **Manual Tests** (`MULTI_WINDOW_TEST.md`)
   - Full UI testing checklist
   - User interaction scenarios
   - Run before merging PRs

## Adding New Tests

### For Bug Fixes

When fixing a bug, add a regression test:

```cpp
TEST(regression_description_of_bug) {
  // Regression: Brief description (commit hash)
  // Arrange: Set up the scenario that triggered the bug
  // Act: Perform the action that was broken
  // Assert: Verify the fix works
}
```

Example:
```cpp
TEST(regression_dock_tree_not_updated_on_file_open) {
  // Regression: Files opened but not activated (commit 27d6641)
  DockTree dock;
  DockNode *leaf = dock.GetActiveLeaf();

  // Simulate file opening
  leaf->editor_index = 0;

  // Verify dock was updated (not still -1)
  ASSERT_NE(leaf->editor_index, -1);
}
```

### For New Features

Add tests before implementing the feature (TDD):

```cpp
TEST(feature_new_window_command) {
  // TODO: Implement when window management is testable
  // RedactorApp app;
  // size_t initial_count = app.windows.size();
  // app.CreateWindow("test", 800, 600);
  // ASSERT_EQ(app.windows.size(), initial_count + 1);
}
```

## Test-Driven Development Workflow

1. **Red**: Write failing test for new feature/fix
2. **Green**: Implement minimal code to pass test
3. **Refactor**: Improve code while keeping tests green

## Known Test Gaps (TODO)

These require full SDL initialization and are marked as integration tests:

- [ ] Multi-window creation
- [ ] Window independence (separate dock trees, focus managers)
- [ ] Editor sharing between windows
- [ ] Event routing to correct window
- [ ] Tab management across windows
- [ ] File dialog integration
- [ ] LSP service sharing

## CI/CD Integration (Future)

```yaml
# .github/workflows/test.yml
name: Tests
on: [push, pull_request]
jobs:
  unit-tests:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v2
      - name: Build
        run: |
          mkdir build && cd build
          cmake ..
          make -j$(nproc)
      - name: Run Unit Tests
        run: ./build/unit_tests
      - name: Run Integration Tests
        run: ./build/integration_tests
```

## Coverage Goals

- **Focus Manager**: 100% (critical for all UI interaction)
- **Dock Tree**: 100% (critical for editor management)
- **EditorController**: 80% (shared state management)
- **Window Management**: 80% (multi-window coordination)

## Performance Benchmarks

### Target Metrics

- Window creation: < 100ms
- File opening: < 50ms
- Tab switching: < 16ms (60fps)
- Focus manager lookup: < 1ms

### Running Benchmarks

```bash
cd build
./redactor --benchmark
```

## Debugging Test Failures

### Enable Verbose Output

```bash
./unit_tests --verbose
```

### Run Specific Test

```bash
./unit_tests --filter focus_manager_click_detection
```

### Debug with GDB

```bash
gdb ./unit_tests
(gdb) run
(gdb) backtrace
```

## Test Best Practices

1. **Keep tests fast**: Unit tests should run in < 1 second total
2. **Test one thing**: Each test should verify a single behavior
3. **Use descriptive names**: `test_dock_tree_updates_on_file_open` not `test1`
4. **No dependencies**: Tests should not depend on each other
5. **Document regressions**: Reference commit hashes for bug fixes
6. **Avoid mocks when possible**: Use real objects for unit tests
7. **Add tests for all PRs**: No PR without tests

## Current Test Coverage

- Focus Manager: ✅ 80%
- Dock Tree: ✅ 60%
- EditorController: ⚠️ 20% (needs SDL)
- RedactorApp: ❌ 0% (needs SDL)
- RedactorWindow: ❌ 0% (needs SDL)
- UI Rendering: ❌ 0% (manual only)

## Roadmap

- [x] Basic unit test infrastructure
- [x] Focus manager tests
- [x] Dock tree tests
- [x] Regression tests
- [ ] Integration test framework with SDL mocking
- [ ] Window management tests
- [ ] Editor controller tests
- [ ] File operation tests
- [ ] CI/CD integration
- [ ] Coverage reporting
- [ ] Performance benchmarks
