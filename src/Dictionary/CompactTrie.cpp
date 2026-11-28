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
  struct NodeToBuild {
    int32_t dictionary_node_index;  // node in the source Dictionary
    uint32_t parent_index;          // index of the parent in the compact trie
    uint32_t letter_from_parent;    // letter on the edge from the parent
    uint32_t word_length;           // letters so far ("QU" counts as two)
  };

  // Every node ever queued stays in this vector, so after the build
  // nodes_to_build[i] describes nodes_[i] (its parent, letter and length).
  std::vector<NodeToBuild> nodes_to_build;
  nodes_to_build.reserve(dictionary.GetTotalNodes());
  nodes_to_build.push_back({Dictionary::GetRootIndex(), 0, 0, 0});
  nodes_.reserve(dictionary.GetTotalNodes());
  size_t total_word_text_length = 0;

  for (size_t node_index = 0; node_index < nodes_to_build.size();
       ++node_index) {
    // Copy: push_back below may reallocate nodes_to_build
    const NodeToBuild current = nodes_to_build[node_index];

    Node compact_node;
    compact_node.first_child = static_cast<uint32_t>(nodes_to_build.size());

    uint32_t remaining_child_letters =
        dictionary.GetChildrenMask(current.dictionary_node_index);
    while (remaining_child_letters != 0) {
      const auto child_letter =
          static_cast<uint32_t>(std::countr_zero(remaining_child_letters));
      remaining_child_letters &= remaining_child_letters - 1;

      int32_t child_dictionary_index = dictionary.GetNextNodeIndex(
          current.dictionary_node_index, static_cast<uint8_t>(child_letter));
      uint32_t child_word_length = current.word_length + 1;

      // The Q face is read as "QU": skip straight to the U node
      if (child_letter == LETTER_Q) {
        child_dictionary_index = dictionary.GetNextNodeIndex(
            child_dictionary_index, static_cast<uint8_t>(LETTER_U));
        ++child_word_length;
        if (child_dictionary_index == -1) {
          continue;
        }
      }

      compact_node.mask |= 1U << child_letter;
      nodes_to_build.push_back({child_dictionary_index,
                                static_cast<uint32_t>(node_index), child_letter,
                                child_word_length});
    }

    if (dictionary.IsWord(current.dictionary_node_index) &&
        current.word_length >= min_word_length) {
      compact_node.mask |= END_OF_WORD_BIT;
      total_word_text_length += current.word_length;
      ++total_words_;
    }
    nodes_.push_back(compact_node);
  }

  // Each word's length is already known, so write its letters backwards
  // directly into the final buffer while following parent links.
  word_spans_.resize(nodes_.size());
  word_text_.resize_and_overwrite(
      total_word_text_length, [&](char *word_text_buffer, size_t) {
        size_t next_word_offset = 0;
        for (size_t word_node_index = 0; word_node_index < nodes_.size();
             ++word_node_index) {
          if (!(nodes_[word_node_index].mask & END_OF_WORD_BIT)) {
            continue;
          }

          const uint32_t word_length =
              nodes_to_build[word_node_index].word_length;
          word_spans_[word_node_index] =
              (static_cast<uint32_t>(next_word_offset) << 8) | word_length;
          next_word_offset += word_length;
          char *write_cursor = word_text_buffer + next_word_offset;
          for (size_t ancestor_index = word_node_index; ancestor_index != 0;
               ancestor_index = nodes_to_build[ancestor_index].parent_index) {
            const uint32_t letter =
                nodes_to_build[ancestor_index].letter_from_parent;
            if (letter == LETTER_Q) {
              *--write_cursor = 'U';
            }
            *--write_cursor = static_cast<char>('A' + letter);
          }
        }
        return next_word_offset;
      });

  // Precompute the 2-letter lookup table (1,728 bytes, L1-resident) so the
  // solver can jump straight to depth-2 paths across the 84 board edges.
  for (uint32_t first_letter = 0; first_letter < Dictionary::ALPHABET_SIZE;
       ++first_letter) {
    const int32_t depth1_node = GetNextNodeIndex(GetRootIndex(), first_letter);
    if (depth1_node == -1) {
      continue;
    }
    if (IsWord(depth1_node)) {
      has_one_letter_words_ = true;
    }
    for (uint32_t second_letter = 0; second_letter < Dictionary::ALPHABET_SIZE;
         ++second_letter) {
      const int32_t depth2_node = GetNextNodeIndex(depth1_node, second_letter);
      const bool depth2_node_is_useful =
          depth2_node != -1 && (IsWord(depth2_node) || HasChildren(depth2_node));
      if (depth2_node_is_useful) {
        depth2_node_by_letter_pair_[first_letter][second_letter] =
            static_cast<uint16_t>(depth2_node);
      }
    }
  }
}
