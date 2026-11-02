#include "test_common.hpp"
#include "Basics/Box.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Owned.hpp"
#if REDACTOR_QUICKJS
#include "Basics/JsValue.hpp"
#endif
#include <cassert>
#include <type_traits>
#include <thread>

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

// A WeakRef follows a RefCnt without keeping its object alive: Lock() gives a
// strong reference while one is left, and an empty one after the last goes. The
// object is destroyed with the last strong reference, the shared block with the
// last reference of either kind (ASan's leak check covers the block).
void test_refcnt_weak()
{
  refcnt_destructor_count = 0;
  WeakRef<TestRefCntObj> weak;
  assert(weak.Expired() && !weak.Lock());
  {
    RefCnt<TestRefCntObj> strong = RefCnt<TestRefCntObj>::Make(7);
    weak = strong;
    WeakRef<TestRefCntObj> copy = weak;
    assert(!weak.Expired() && !copy.Expired());
    {
      RefCnt<TestRefCntObj> locked = copy.Lock();
      assert(locked && locked->value == 7 && locked.get() == strong.get());
      assert(strong.cb->count.load() == 2);
    }
    assert(strong.cb->count.load() == 1);
  }
  assert(refcnt_destructor_count == 1);  // gone, though weak still points at it
  assert(weak.Expired() && !weak.Lock());

  // Moving a weak reference doesn't count it twice; the block goes with the last one.
  WeakRef<TestRefCntObj> moved = std::move(weak);
  assert(moved.Expired());
  {
    RefCnt<TestRefCntObj> again = RefCnt<TestRefCntObj>::Make(8);
    moved = again;  // dropping the old block, following a new one
    assert(moved.Lock()->value == 8);
  }
  assert(refcnt_destructor_count == 2 && moved.Expired());
}
REGISTER_TEST(test_refcnt_weak);

// Lock() racing the last strong reference going away never revives the object:
// each one is destroyed exactly once, and a Lock() either gets it whole or nothing.
void test_refcnt_weak_lock_races_release()
{
  refcnt_destructor_count = 0;
  constexpr int rounds = 2000;
  for (int i = 0; i < rounds; i++) {
    RefCnt<TestRefCntObj> strong = RefCnt<TestRefCntObj>::Make(i);
    WeakRef<TestRefCntObj> weak = strong;
    std::thread locker([weak, i] {
      for (int j = 0; j < 50; j++) {
        if (RefCnt<TestRefCntObj> locked = weak.Lock()) {
          assert(locked->value == i);
        }
      }
    });
    strong.Release();
    locker.join();
    assert(weak.Expired());
  }
  assert(refcnt_destructor_count == rounds);
}
REGISTER_TEST(test_refcnt_weak_lock_races_release);

static int owned_freed_last = 0;
static int owned_free_count = 0;
static void OwnedTestFree(int v)
{
  owned_freed_last = v;
  owned_free_count++;
}

void test_owned()
{
  using Fd = Owned<int, OwnedTestFree, -1>;
  owned_free_count = 0;
  {
    Fd empty;
    assert(!empty);
    assert(empty.get() == -1);
  }
  assert(owned_free_count == 0); // the null value is never freed
  {
    Fd a(0); // 0 is a value, not null, for this handle
    assert(a);
    Fd b = std::move(a);
    assert(!a && b.get() == 0);
    b = Fd(7); // move-assign frees what b held
    assert(owned_free_count == 1 && owned_freed_last == 0);
    b.Reset(8);
    assert(owned_free_count == 2 && owned_freed_last == 7);
    assert(b.Release() == 8);
    assert(!b);
  }
  assert(owned_free_count == 2); // released, so not freed again
  {
    Fd c(3);
    *c.Out() = 4; // Out frees what it held, then takes the new handle
    assert(owned_free_count == 3 && owned_freed_last == 3);
  }
  assert(owned_free_count == 4 && owned_freed_last == 4);
}
REGISTER_TEST(test_owned);

#if REDACTOR_QUICKJS
void test_js_value()
{
  JsRuntimeOwned rt(JS_NewRuntime());
  JsContextOwned ctx(JS_NewContext(rt));
  assert(rt && ctx);
  {
    JsValue s(ctx, JS_NewString(ctx, "hello"));
    JsValue moved = std::move(s);
    assert(s.IsUndefined());
    JsCString text(ctx, moved.get());
    assert(text && text.view() == "hello");
    JsValue thrown(ctx, JS_Eval(ctx, "throw 1", 7, "<test>", JS_EVAL_TYPE_GLOBAL));
    assert(thrown.IsException());
    JsValue exception(ctx, JS_GetException(ctx));
  }
  // Every value was freed before the context: JS_FreeRuntime asserts on leaks
  // in debug builds of QuickJS, and the context and runtime go here.
}
REGISTER_TEST(test_js_value);
#endif

// Assigning a Box or RefCnt from something its own old value owns (dropping
// the head of a list: node = node->next) takes the new value before letting
// go of the old one, which would otherwise take the new one down with it.
static int chain_destroyed = 0;

struct BoxChainNode {
  int value;
  Box<BoxChainNode> next;
  BoxChainNode(int v) : value(v) {}
  ~BoxChainNode() { chain_destroyed++; }
};

struct RefCntChainNode {
  int value;
  RefCnt<RefCntChainNode> next;
  RefCntChainNode(int v) : value(v) {}
  ~RefCntChainNode() { chain_destroyed++; }
};

void test_raii_assign_from_owned_value()
{
  chain_destroyed = 0;
  {
    Box<BoxChainNode> head = Box<BoxChainNode>::Make(1);
    head->next = Box<BoxChainNode>::Make(2);
    head->next->next = Box<BoxChainNode>::Make(3);
    head = std::move(head->next);
    assert(chain_destroyed == 1);
    assert(head && head->value == 2);
    assert(head->next && head->next->value == 3);
  }
  assert(chain_destroyed == 3);

  // RefCnt, by copy and by move.
  chain_destroyed = 0;
  {
    RefCnt<RefCntChainNode> head = RefCnt<RefCntChainNode>::Make(1);
    head->next = RefCnt<RefCntChainNode>::Make(2);
    head->next->next = RefCnt<RefCntChainNode>::Make(3);
    head = head->next;
    assert(chain_destroyed == 1);
    assert(head && head->value == 2 && head.cb->count.load() == 1);
    head = std::move(head->next);
    assert(chain_destroyed == 2);
    assert(head && head->value == 3 && head.cb->count.load() == 1);
  }
  assert(chain_destroyed == 3);

  // A WeakRef assigned from one inside the object it follows.
  struct WeakHolder { WeakRef<int> w; };
  {
    RefCnt<int> target = RefCnt<int>::Make(7);
    RefCnt<WeakHolder> holder = RefCnt<WeakHolder>::Make();
    holder->w = WeakRef<int>(target);
    WeakRef<int> w = holder->w;
    holder = RefCnt<WeakHolder>();
    assert(w.Lock() && *w.Lock() == 7);
  }
}
REGISTER_TEST(test_raii_assign_from_owned_value);
