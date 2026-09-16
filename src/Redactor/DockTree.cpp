#include "DockTree.hpp"

DockTree::DockTree()
{
  root = std::make_unique<DockNode>();
  root->id = next_id++;
  root->split = DockSplitDirection::NONE;
  active_leaf_id = root->id;
}

void DockTree::Layout(Rect bounds)
{
  if (!root) return;
  LayoutRecursive(root.get(), bounds);
}

static void PropagateRectsUp(DockNode *node)
{
  if (!node || node->IsLeaf()) return;
  PropagateRectsUp(node->first.get());
  PropagateRectsUp(node->second.get());
  // Compute this split node's rect as the union of its children
  if (node->first && node->second) {
    float x = std::min(node->first->computed_rect.x, node->second->computed_rect.x);
    float y = std::min(node->first->computed_rect.y, node->second->computed_rect.y);
    float r = std::max(node->first->computed_rect.x + node->first->computed_rect.w,
                       node->second->computed_rect.x + node->second->computed_rect.w);
    float b = std::max(node->first->computed_rect.y + node->first->computed_rect.h,
                       node->second->computed_rect.y + node->second->computed_rect.h);
    node->computed_rect = {x, y, r - x, b - y};
  }
}

void DockTree::LayoutRecursive(DockNode *node, Rect rect)
{
  if (!node) return;
  node->computed_rect = rect;

  if (node->IsLeaf()) return;

  float r = std::clamp(node->ratio, 0.1f, 0.9f);

  if (node->split == DockSplitDirection::HORIZONTAL) {
    float w1 = rect.w * r;
    float w2 = rect.w - w1;
    if (node->first) {
      LayoutRecursive(node->first.get(), {rect.x, rect.y, w1, rect.h});
    }
    if (node->second) {
      LayoutRecursive(node->second.get(), {rect.x + w1, rect.y, w2, rect.h});
    }
  } else if (node->split == DockSplitDirection::VERTICAL) {
    float h1 = rect.h * r;
    float h2 = rect.h - h1;
    if (node->first) {
      LayoutRecursive(node->first.get(), {rect.x, rect.y, rect.w, h1});
    }
    if (node->second) {
      LayoutRecursive(node->second.get(), {rect.x, rect.y + h1, rect.w, h2});
    }
  }
}

bool DockTree::Split(uint64_t leaf_id, DockSplitDirection direction, float ratio, bool insert_first)
{
  if (direction == DockSplitDirection::NONE) return false;

  DockNode *target = FindNode(leaf_id);
  if (!target || !target->IsLeaf()) return false;

  target->split = direction;
  target->ratio = std::clamp(ratio, 0.1f, 0.9f);

  auto child1 = std::make_unique<DockNode>();
  child1->id = next_id++;
  child1->split = DockSplitDirection::NONE;
  
  auto child2 = std::make_unique<DockNode>();
  child2->id = next_id++;
  child2->split = DockSplitDirection::NONE;
  
  if (insert_first) {
    child1->editor_index = -1;
    
    child2->tabs = std::move(target->tabs);
    child2->active_tab_index = target->active_tab_index;
    child2->editor_index = target->editor_index;
    active_leaf_id = child1->id;
  } else {
    child1->tabs = std::move(target->tabs);
    child1->active_tab_index = target->active_tab_index;
    child1->editor_index = target->editor_index;
    
    child2->editor_index = -1;
    active_leaf_id = child2->id;
  }

  target->tabs.clear();
  target->first = std::move(child1);
  target->second = std::move(child2);

  return true;
}

bool DockTree::CloseLeaf(uint64_t leaf_id)
{
  if (!root || root->IsLeaf()) return false;
  return RemoveLeafRecursive(root, leaf_id);
}

bool DockTree::RemoveLeafRecursive(std::unique_ptr<DockNode> &node, uint64_t leaf_id)
{
  if (!node || node->IsLeaf()) return false;

  if (node->first && node->first->id == leaf_id) {
    // Replace node with node->second
    std::unique_ptr<DockNode> survivor = std::move(node->second);
    node = std::move(survivor);
    auto leaves = GetAllLeaves();
    if (!leaves.empty()) active_leaf_id = leaves[0]->id;
    return true;
  }

  if (node->second && node->second->id == leaf_id) {
    // Replace node with node->first
    std::unique_ptr<DockNode> survivor = std::move(node->first);
    node = std::move(survivor);
    auto leaves = GetAllLeaves();
    if (!leaves.empty()) active_leaf_id = leaves[0]->id;
    return true;
  }

  if (node->first && RemoveLeafRecursive(node->first, leaf_id)) return true;
  if (node->second && RemoveLeafRecursive(node->second, leaf_id)) return true;

  return false;
}

bool DockTree::AddTab(uint64_t leaf_id, int editor_index)
{
  DockNode *leaf = FindNode(leaf_id);
  if (!leaf || !leaf->IsLeaf()) return false;

  leaf->tabs.push_back(editor_index);
  leaf->active_tab_index = leaf->tabs.size() - 1;
  leaf->editor_index = editor_index;
  return true;
}

bool DockTree::CloseTab(uint64_t leaf_id, size_t tab_index)
{
  DockNode *leaf = FindNode(leaf_id);
  if (!leaf || !leaf->IsLeaf() || tab_index >= leaf->tabs.size()) return false;

  leaf->tabs.erase(leaf->tabs.begin() + tab_index);
  if (leaf->active_tab_index >= leaf->tabs.size() && !leaf->tabs.empty()) {
    leaf->active_tab_index = leaf->tabs.size() - 1;
  }
  
  if (leaf->tabs.empty()) {
    leaf->editor_index = -1;
  } else {
    leaf->editor_index = leaf->tabs[leaf->active_tab_index];
  }
  return true;
}

bool DockTree::ReorderTab(uint64_t from_leaf_id, int from_pos, uint64_t to_leaf_id, int to_pos,
    bool *out_from_leaf_emptied)
{
  if (out_from_leaf_emptied) *out_from_leaf_emptied = false;

  DockNode *from_leaf = FindNode(from_leaf_id);
  DockNode *to_leaf = FindNode(to_leaf_id);
  if (!from_leaf || !to_leaf || !from_leaf->IsLeaf() || !to_leaf->IsLeaf()) return false;
  if (from_pos < 0 || from_pos >= (int)from_leaf->tabs.size()) return false;

  int editor_idx = from_leaf->tabs[from_pos];

  if (from_leaf == to_leaf) {
    if (from_pos == to_pos) return true;
    from_leaf->tabs.erase(from_leaf->tabs.begin() + from_pos);
    if (to_pos > from_pos) to_pos--;
    from_leaf->tabs.insert(from_leaf->tabs.begin() + to_pos, editor_idx);

    from_leaf->active_tab_index = to_pos;
    from_leaf->editor_index = editor_idx;
    return true;
  }

  from_leaf->tabs.erase(from_leaf->tabs.begin() + from_pos);
  if (to_pos < 0 || to_pos > (int)to_leaf->tabs.size()) to_pos = (int)to_leaf->tabs.size();
  to_leaf->tabs.insert(to_leaf->tabs.begin() + to_pos, editor_idx);

  from_leaf->active_tab_index = std::min(from_leaf->active_tab_index, from_leaf->tabs.empty() ? (size_t)0 : from_leaf->tabs.size() - 1);
  from_leaf->editor_index = from_leaf->tabs.empty() ? -1 : from_leaf->tabs[from_leaf->active_tab_index];

  to_leaf->active_tab_index = to_pos;
  to_leaf->editor_index = editor_idx;

  if (out_from_leaf_emptied) *out_from_leaf_emptied = from_leaf->tabs.empty();
  return true;
}

bool DockTree::SelectTab(uint64_t leaf_id, size_t tab_index)
{
  DockNode *leaf = FindNode(leaf_id);
  if (!leaf || !leaf->IsLeaf() || tab_index >= leaf->tabs.size()) return false;

  leaf->active_tab_index = tab_index;
  leaf->editor_index = leaf->tabs[tab_index];
  active_leaf_id = leaf_id;
  return true;
}

DockNode *DockTree::FindNode(uint64_t node_id)
{
  return FindNodeRecursive(root.get(), node_id);
}

DockNode *DockTree::FindNodeRecursive(DockNode *current, uint64_t node_id)
{
  if (!current) return nullptr;
  if (current->id == node_id) return current;

  if (auto *f = FindNodeRecursive(current->first.get(), node_id)) return f;
  if (auto *s = FindNodeRecursive(current->second.get(), node_id)) return s;

  return nullptr;
}

DockNode *DockTree::GetActiveLeaf()
{
  DockNode *leaf = FindNode(active_leaf_id);
  if (leaf && leaf->IsLeaf()) return leaf;

  auto leaves = GetAllLeaves();
  if (!leaves.empty()) {
    active_leaf_id = leaves[0]->id;
    return leaves[0];
  }
  return nullptr;
}

std::vector<DockNode *> DockTree::GetAllLeaves()
{
  std::vector<DockNode *> leaves;
  CollectLeavesRecursive(root.get(), leaves);
  return leaves;
}

void DockTree::CollectLeavesRecursive(DockNode *node, std::vector<DockNode *> &leaves)
{
  if (!node) return;
  if (node->IsLeaf()) {
    leaves.push_back(node);
  } else {
    CollectLeavesRecursive(node->first.get(), leaves);
    CollectLeavesRecursive(node->second.get(), leaves);
  }
}

size_t DockTree::LeafCount() const
{
  std::vector<DockNode *> leaves;
  const_cast<DockTree *>(this)->CollectLeavesRecursive(root.get(), leaves);
  return leaves.size();
}

void DockTree::PropagateRects()
{
  if (root) PropagateRectsUp(root.get());
}

std::optional<DockTree::DividerHit> DockTree::FindDividerAt(float x, float y, float tolerance) const
{
  std::optional<DividerHit> result;
  if (root) FindDividerRecursive(root.get(), x, y, tolerance, result);
  return result;
}

void DockTree::FindDividerRecursive(const DockNode *node, float x, float y, float tol, std::optional<DividerHit> &out) const
{
  if (!node || node->IsLeaf()) return;

  const Rect &r = node->computed_rect;
  float ratio = std::clamp(node->ratio, 0.1f, 0.9f);

  if (node->split == DockSplitDirection::HORIZONTAL) {
    float div_x = r.x + r.w * ratio;
    if (x >= div_x - tol && x <= div_x + tol && y >= r.y && y <= r.y + r.h) {
      out = DividerHit{node->id, DockSplitDirection::HORIZONTAL};
      return;
    }
  } else if (node->split == DockSplitDirection::VERTICAL) {
    float div_y = r.y + r.h * ratio;
    if (y >= div_y - tol && y <= div_y + tol && x >= r.x && x <= r.x + r.w) {
      out = DividerHit{node->id, DockSplitDirection::VERTICAL};
      return;
    }
  }

  FindDividerRecursive(node->first.get(), x, y, tol, out);
  if (!out) FindDividerRecursive(node->second.get(), x, y, tol, out);
}

DockNode *DockTree::FindLeafAt(float x, float y) const
{
  std::vector<DockNode*> leaves;
  // Use a hacky recursive lambda since we don't have a const version of CollectLeavesRecursive
  auto rec = [&](auto& self, DockNode* node) -> DockNode* {
    if (!node) return nullptr;
    if (node->IsLeaf()) {
      if (x >= node->computed_rect.x && x <= node->computed_rect.x + node->computed_rect.w &&
          y >= node->computed_rect.y && y <= node->computed_rect.y + node->computed_rect.h) {
        return node;
      }
      return nullptr;
    }
    DockNode* found = self(self, node->first.get());
    if (found) return found;
    return self(self, node->second.get());
  };
  return rec(rec, root.get());
}
