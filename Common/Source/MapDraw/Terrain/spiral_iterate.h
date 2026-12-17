// Copyright (c) 2025, Bruno de Lacheisserie
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//  * Redistributions of source code must retain the above copyright notice,
//    this list of conditions and the following disclaimer.
//  * Redistributions in binary form must reproduce the above copyright
//    notice, this list of conditions and the following disclaimer in the
//    documentation and/or other materials provided with the distribution.
//  * Neither the name of  nor the names of its contributors may be used to
//    endorse or promote products derived from this software without specific
//    prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.

#ifndef _spiral_iterator_h_
#define _spiral_iterator_h_

#include <cstddef> // for size_t
#include <cstdio> // for ssize_t (POSIX)
#include <utility>

// Generic Spiral Iterator - works with any callback function
template <typename Func>
void spiral_iterate(size_t width, size_t height, Func callback) {
  if (width == 0 || height == 0) {
    return;
  }

  size_t cx = width / 2;
  size_t cy = height / 2;
  size_t x = cx, y = cy;

  // Process center
  if (!callback(x, y, 0)) {
    return;
  }

  int steps = 1;
  size_t idx = 1;

  // Direction vectors: right, down, left, up
  int dx[] = {1, 0, -1, 0};
  int dy[] = {0, 1, 0, -1};
  int dir = 0;

  while (idx < width * height) {
    for (int turn = 0; turn < 2; turn++) {
      for (int i = 0; i < steps && idx < width * height; i++) {
        // Calculate next position using signed arithmetic
        ssize_t next_x = static_cast<ssize_t>(x) + dx[dir];
        ssize_t next_y = static_cast<ssize_t>(y) + dy[dir];

        // Check bounds before converting
        if (next_x >= 0 && next_x < static_cast<ssize_t>(width) &&
            next_y >= 0 && next_y < static_cast<ssize_t>(height)) {
          x = static_cast<size_t>(next_x);
          y = static_cast<size_t>(next_y);
          if (!callback(x, y, idx)) {
            return;
          }
          idx++;
        }
        else {
          // Update position even if out of bounds for correct spiral geometry
          x = static_cast<size_t>(next_x);
          y = static_cast<size_t>(next_y);
        }
      }
      dir = (dir + 1) % 4;
    }
    steps++;
  }
}

// Overload for square grids
template <typename Func>
void spiral_iterate(size_t size, Func callback) {
  spiral_iterate(size, size, std::forward<Func>(callback));
}

#endif // _spiral_iterator_h_
