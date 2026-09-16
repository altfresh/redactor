#pragma once

#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include <vector>
#include <memory>
#include <string>
#include <algorithm>
#include <optional>

enum class DockSplitDirection {
  NONE,
  HORIZONTAL, // Left | Right
  VERTICAL    // Top / Bottom
};

struct DockNode {
  uint64_t id = 0;
  DockSplitDirection split = DockSplitDirection::NONE;
  float ratio = 0.5f; // Split ratio [0.1, 0.9]

  std::unique_ptr<DockNode> first;
  std::unique_ptr<DockNode> second;

  int editor_index = -1; // Currently active editor index in this leaf (-1 = empty/home)

  std::vector<int> tabs; // Editor indices belonging to this leaf
  size_t active_tab_index = 0;
  Rect computed_rect{0, 0, 0, 0};

  bool IsLeaf() const { return split == DockSplitDirection::NONE; }
};

class DockTree {
public:
  std::unique_ptr<DockNode> root;
  uint64_t active_leaf_id = 1;
  uint64_t next_id = 1;

  DockTree();

  // Compute bounding boxes for all leaf nodes based on parent container rect
  void Layout(Rect bounds);

  // Split specified leaf node into two
  bool Split(uint64_t leaf_id, DockSplitDirection direction, float ratio = 0.5f, bool insert_first = false);

  // Close / remove a leaf node and merge sibling back to parent
  bool CloseLeaf(uint64_t leaf_id);

  // Tab management
  bool AddTab(uint64_t leaf_id, int editor_index);
  bool CloseTab(uint64_t leaf_id, size_t tab_index);
  bool SelectTab(uint64_t leaf_id, size_t tab_index);

  // Moves the tab at from_leaf's from_pos to to_leaf's to_pos (same leaf
  // for a plain reorder, different leaves for a cross-pane drag). The
  // moved tab always becomes the active tab of its new leaf — this is
  // deliberately not derived from either leaf's prior active_tab_index,
  // which is exactly what an earlier version of this got wrong: reusing
  // a stale index into an array whose order had just changed moved the
  // right tab but silently activated whatever else ended up at that
  // position. If out_from_leaf_emptied is non-null, it's set to whether
  // from_leaf ended up with zero tabs (a caller with access to other
  // leaves, e.g. RedactorWindow's pending_close_leaves, should probably
  // close it in that case — DockTree alone won't, since "the last
  // remaining leaf" is a valid, non-collapsible state it can't tell
  // apart from "one of several").
  bool ReorderTab(uint64_t from_leaf_id, int from_pos, uint64_t to_leaf_id, int to_pos,
      bool *out_from_leaf_emptied = nullptr);

  // Navigation & Queries
  DockNode *FindNode(uint64_t node_id);
  DockNode *GetActiveLeaf();
  std::vector<DockNode *> GetAllLeaves();
  size_t LeafCount() const;

  // Recompute split node rects from leaf rects (call after leaf computed_rects are set)
  void PropagateRects();

  DockNode *FindLeafAt(float x, float y) const;

  struct DividerHit { uint64_t node_id; DockSplitDirection direction; };
  std::optional<DividerHit> FindDividerAt(float x, float y, float tolerance) const;

private:
  DockNode *FindNodeRecursive(DockNode *current, uint64_t node_id);
  void LayoutRecursive(DockNode *node, Rect rect);
  void CollectLeavesRecursive(DockNode *node, std::vector<DockNode *> &leaves);
  bool RemoveLeafRecursive(std::unique_ptr<DockNode> &node, uint64_t leaf_id);
  void FindDividerRecursive(const DockNode *node, float x, float y, float tol, std::optional<DividerHit> &out) const;
};
