#pragma once

#include <iostream>
#include <string>
#include <vector>
#include <functional>
#include <cassert>
#include <chrono>

struct TestCase
{
  std::string name;
  std::function<void()> func;
};

class TestRegistry
{
public:
  static TestRegistry &Instance()
  {
    static TestRegistry instance;
    return instance;
  }

  void Register(const std::string &name, std::function<void()> func)
  {
    tests.push_back({name, std::move(func)});
  }

  const std::vector<TestCase> &GetTests() const
  {
    return tests;
  }

private:
  std::vector<TestCase> tests;
};

struct TestRegistrar
{
  TestRegistrar(const std::string &name, std::function<void()> func)
  {
    TestRegistry::Instance().Register(name, std::move(func));
  }
};

#define REGISTER_TEST(func_name) \
  static TestRegistrar _registrar_##func_name(#func_name, func_name)
