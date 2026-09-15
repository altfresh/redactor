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

struct DockTab {
  std::string id;
  std::string title;
  std::string file_path;
  bool is_active = false;
  bool is_dirty = false;
};

struct DockNode {
  uint64_t id = 0;
  DockSplitDirection split = DockSplitDirection::NONE;
  float ratio = 0.5f; // Split ratio [0.1, 0.9]

  std::unique_ptr<DockNode> first;
  std::unique_ptr<DockNode> second;

  int editor_index = -1; // Index into EditorController::editors (-1 = empty/home)

  std::vector<DockTab> tabs;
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
  bool AddTab(uint64_t leaf_id, const DockTab &tab);
  bool CloseTab(uint64_t leaf_id, size_t tab_index);
  bool SelectTab(uint64_t leaf_id, size_t tab_index);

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
