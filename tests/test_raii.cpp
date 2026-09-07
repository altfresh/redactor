#include "test_common.hpp"
#include "Basics/Box.hpp"
#include "Basics/RefCnt.hpp"
#include <cassert>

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
