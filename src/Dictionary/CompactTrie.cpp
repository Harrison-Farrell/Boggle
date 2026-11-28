#include "CompactTrie.h"

// system includes
#include <bit>
#include <cstdint>
#include <string>
#include <vector>

// local includes
#include "Dictionary.h"

namespace {
constexpr uint32_t LETTER_Q = 'Q' - 'A';
constexpr uint32_t LETTER_U = 'U' - 'A';
} // namespace

CompactTrie::CompactTrie(const Dictionary &dictionary,
                         uint32_t min_word_length) {
  // Nodes are laid out breadth first, so the children of each node end up
  // next to each other in the order they are discovered.
  struct Pending {
    int32_t source;  // node in the Dictionary
    uint32_t parent; // index of the parent in the compact trie
    uint32_t letter; // letter on the edge from the parent
    uint32_t depth;  // word length so far ("QU" counts as two)
  };

  std::vector<Pending> queue;
  queue.reserve(dictionary.GetTotalNodes());
  queue.push_back({Dictionary::GetRootIndex(), 0, 0, 0});
  nodes_.reserve(dictionary.GetTotalNodes());
  size_t word_text_size = 0;

  for (size_t head = 0; head < queue.size(); ++head) {
    // Copy: push_back below may reallocate the queue
    const Pending current = queue[head];

    Node node;
    node.first_child = static_cast<uint32_t>(queue.size());

    uint32_t letters = dictionary.GetChildrenMask(current.source);
    while (letters != 0) {
      const auto letter = static_cast<uint32_t>(std::countr_zero(letters));
      letters &= letters - 1;

      int32_t child = dictionary.GetNextNodeIndex(
          current.source, static_cast<uint8_t>(letter));
      uint32_t depth = current.depth + 1;

      // The Q face is read as "QU": skip straight to the U node
      if (letter == LETTER_Q) {
        child = dictionary.GetNextNodeIndex(child, static_cast<uint8_t>(LETTER_U));
        ++depth;
        if (child == -1) {
          continue;
        }
      }

      node.mask |= 1U << letter;
      queue.push_back({child, static_cast<uint32_t>(head), letter, depth});
    }

    if (dictionary.IsWord(current.source) && current.depth >= min_word_length) {
      node.mask |= END_OF_WORD_BIT;
      word_text_size += current.depth;
      ++total_words_;
    }
    nodes_.push_back(node);
  }

  // Each word's length is already known, so write its letters backwards
  // directly into the final buffer while following parent links.
  word_spans_.resize(nodes_.size());
  word_text_.resize_and_overwrite(word_text_size, [&](char *text, size_t) {
    size_t offset = 0;
    for (size_t index = 0; index < nodes_.size(); ++index) {
      if (!(nodes_[index].mask & END_OF_WORD_BIT)) {
        continue;
      }

      const uint32_t length = queue[index].depth;
      word_spans_[index] = (static_cast<uint32_t>(offset) << 8) | length;
      offset += length;
      char *end = text + offset;
      for (size_t node = index; node != 0; node = queue[node].parent) {
        const uint32_t letter = queue[node].letter;
        if (letter == LETTER_Q) {
          *--end = 'U';
        }
        *--end = static_cast<char>('A' + letter);
      }
    }
    return offset;
  });

  // Precompute the 2-letter lookup table (1,728 bytes, L1-resident) so the
  // solver can jump straight to depth-2 paths across the 84 board edges.
  for (uint32_t l0 = 0; l0 < Dictionary::ALPHABET_SIZE; ++l0) {
    const int32_t n1 = GetNextNodeIndex(GetRootIndex(), l0);
    if (n1 == -1) {
      continue;
    }
    if (IsWord(n1)) {
      has_depth1_words_ = true;
    }
    for (uint32_t l1 = 0; l1 < Dictionary::ALPHABET_SIZE; ++l1) {
      const int32_t n2 = GetNextNodeIndex(n1, l1);
      if (n2 != -1 && (IsWord(n2) || HasChildren(n2))) {
        pair_nodes_[l0][l1] = static_cast<uint16_t>(n2);
      }
    }
  }
}
