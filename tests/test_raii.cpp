#include "test_common.hpp"
#include "Basics/Box.hpp"
#include "Basics/RefCnt.hpp"
#include <cassert>
#include <type_traits>

static int box_destructor_count = 0;
static int refcnt_destructor_count = 0;

struct TestBoxObj {
  int value;
  TestBoxObj(int v) : value(v) {}
  ~TestBoxObj() { box_destructor_count++; }
};

struct TestRefCntObj {
  int value;
  TestRefCntObj(int v) : value(v) {}
  ~TestRefCntObj() { refcnt_destructor_count++; }
};

void test_box()
{
  box_destructor_count = 0;
  {
    Box<TestBoxObj> b = Box<TestBoxObj>::Make(42);
    assert(b);
    assert(b->value == 42);
    
    Box<TestBoxObj> b2 = std::move(b);
    assert(!b);
    assert(b2);
    assert(b2->value == 42);
  }
  assert(box_destructor_count == 1);
}
REGISTER_TEST(test_box);

static int box_base_destructor_count = 0;
static int box_derived_destructor_count = 0;

struct TestBoxBase {
  virtual ~TestBoxBase() { box_base_destructor_count++; }
  virtual int Value() const = 0;
};

// A second base first, so TestBoxBase isn't at the start of the object: a Box<TestBoxBase>
// holds a pointer into the middle of the allocation and must free its start.
struct TestBoxOther {
  virtual ~TestBoxOther() = default;
  long padding[4] = {};
};

struct TestBoxDerived : TestBoxOther, TestBoxBase {
  int value;
  TestBoxDerived(int v) : value(v) {}
  ~TestBoxDerived() override { box_derived_destructor_count++; }
  int Value() const override { return value; }
};

// A Box<Derived> moves into a Box<Base> (when Base has a virtual destructor), and
// destroying it runs the derived destructor and frees the whole allocation.
void test_box_upcast()
{
  box_base_destructor_count = 0;
  box_derived_destructor_count = 0;
  {
    Box<TestBoxBase> b = Box<TestBoxDerived>::Make(7);
    assert(b);
    assert(b->Value() == 7);
    assert((void *)b.get() != dynamic_cast<void *>(b.get()));

    Box<TestBoxBase> b2;
    b2 = std::move(b);
    assert(!b);
    assert(b2->Value() == 7);

    b2 = Box<TestBoxDerived>::Make(8);  // frees the first object
    assert(box_derived_destructor_count == 1);
    assert(b2->Value() == 8);
  }
  assert(box_derived_destructor_count == 2);
  assert(box_base_destructor_count == 2);

  static_assert(std::is_constructible_v<Box<TestBoxBase>, Box<TestBoxDerived> &&>);
  static_assert(!std::is_constructible_v<Box<TestBoxDerived>, Box<TestBoxBase> &&>);
  static_assert(!std::is_constructible_v<Box<TestBoxObj>, Box<TestBoxBase> &&>);
}
REGISTER_TEST(test_box_upcast);

struct TestThrowsOnConstruction {
  explicit TestThrowsOnConstruction(int) { throw 42; }
};

// A constructor that throws gets its memory back: Make frees it before passing the
// exception on (ASan's leak check catches it otherwise).
void test_box_and_refcnt_make_when_the_constructor_throws()
{
  bool caught = false;
  try {
    Box<TestThrowsOnConstruction> b = Box<TestThrowsOnConstruction>::Make(1);
  } catch (int) {
    caught = true;
  }
  assert(caught);

  caught = false;
  try {
    RefCnt<TestThrowsOnConstruction> r = RefCnt<TestThrowsOnConstruction>::Make(1);
  } catch (int) {
    caught = true;
  }
  assert(caught);
}
REGISTER_TEST(test_box_and_refcnt_make_when_the_constructor_throws);

void test_refcnt()
{
  refcnt_destructor_count = 0;
  {
    RefCnt<TestRefCntObj> r1 = RefCnt<TestRefCntObj>::Make(100);
    assert(r1);
    assert(r1->value == 100);
    assert(r1.cb->count.load() == 1);
    
    {
      RefCnt<TestRefCntObj> r2 = r1;
      assert(r2);
      assert(r2->value == 100);
      assert(r1.cb->count.load() == 2);
    }
    
    assert(r1.cb->count.load() == 1);
  }
  assert(refcnt_destructor_count == 1);
}
REGISTER_TEST(test_refcnt);
