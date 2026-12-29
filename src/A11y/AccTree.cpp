#include "A11y/A11y.hpp"
#include <algorithm>

void AccTree::Clear()
{
  nodes.clear();
  root = 0;
  focused = 0;
}

AccNode *AccTree::Find(U64 id)
{
  auto it = nodes.find(id);
  return it == nodes.end() ? nullptr : &it->second;
}

const AccNode *AccTree::Find(U64 id) const
{
  auto it = nodes.find(id);
  return it == nodes.end() ? nullptr : &it->second;
}

I64 AccTree::IndexInParent(U64 id) const
{
  const AccNode *n = Find(id);
  if (!n || n->parent == 0) return -1;
  const AccNode *p = Find(n->parent);
  if (!p) return -1;
  for (UZ i = 0; i < p->children.size(); i++)
    if (p->children[i] == id) return (I64)i;
  return -1;
}

static void NameValueStateDiff(const AccNode &a, const AccNode &b,
                               std::vector<AccEvent> &out)
{
  if (a.name != b.name)
    out.push_back({AccEventKind::NameChanged, b.id, b.name, 0, 0});
  if (a.value != b.value)
    out.push_back({AccEventKind::ValueChanged, b.id, b.value, 0, 0});
  if (a.description != b.description)
    out.push_back({AccEventKind::DescriptionChanged, b.id, b.description, 0, 0});

  U32 changed = a.states ^ b.states;
  // Emit one StateChanged per differing bit, as AT-SPI/UIA expect.
  for (U32 bit = 1; bit; bit <<= 1)
  {
    if (changed & bit)
      out.push_back({AccEventKind::StateChanged, b.id, "",
                     (I64)bit, (b.states & bit) ? 1 : 0});
  }

  const AccRect &ra = a.bounds, &rb = b.bounds;
  if (ra.x != rb.x || ra.y != rb.y || ra.w != rb.w || ra.h != rb.h)
    out.push_back({AccEventKind::BoundsChanged, b.id, "", 0, 0});
}

void AccDiffTrees(const AccTree &prev, const AccTree &cur,
                  std::vector<AccEvent> &out)
{
  // If the root changed entirely, tell the backend to re-read everything.
  if (prev.root != cur.root || prev.nodes.empty())
  {
    out.push_back({AccEventKind::TreeReset, cur.root, "", 0, 0});
  }
  else
  {
    // Removed nodes.
    for (auto &kv : prev.nodes)
      if (cur.nodes.find(kv.first) == cur.nodes.end())
        out.push_back({AccEventKind::NodeRemoved, kv.first, "", 0, 0});

    // Added and changed nodes.
    for (auto &kv : cur.nodes)
    {
      auto it = prev.nodes.find(kv.first);
      if (it == prev.nodes.end())
        out.push_back({AccEventKind::NodeAdded, kv.first, "", 0, 0});
      else
        NameValueStateDiff(it->second, kv.second, out);
    }
  }

  if (prev.focused != cur.focused && cur.focused != 0)
    out.push_back({AccEventKind::FocusChanged, cur.focused, "", 0, 0});
}
