#pragma once

#include <functional>
#include <unordered_map>
#include <typeindex>
#include <vector>

struct EventBus
{
  using Handler = std::function<void(const void*)>;
  
  std::unordered_map<std::type_index, std::vector<Handler>> _handlers;
  
  static EventBus &Instance() {
    static EventBus bus;
    return bus;
  }
  
  template<typename T>
  void Subscribe(Handler handler) {
    _handlers[std::type_index(typeid(T))].push_back(handler);
  }
  
  template<typename T>
  void UnsubscribeAll() {
    _handlers.erase(std::type_index(typeid(T)));
  }
  
  template<typename T>
  void Publish(const T &event) {
    auto it = _handlers.find(std::type_index(typeid(T)));
    if (it == _handlers.end()) return;
    for (auto &handler : it->second) {
      handler(static_cast<const void*>(&event));
    }
  }
  
  void Clear() {
    _handlers.clear();
  }
};

template<typename T>
struct EventHandler
{
  std::function<void(const T&)> callback;
  
  EventHandler(std::function<void(const T&)> cb) : callback(cb) {
    EventBus::Instance().Subscribe<T>([this](const void *e) {
      callback(*static_cast<const T*>(e));
    });
  }
  
  ~EventHandler() {
    EventBus::Instance().UnsubscribeAll<T>();
  }
};
