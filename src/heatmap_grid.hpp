#pragma once

#include <cstdint>

struct HeatmapGrid {
    struct Span { int begin, end; };
    struct Counts { unsigned reads = 0, writes = 0; };

    int dim, cells;

    Span span(int cell) const { return {cell * dim / cells, (cell + 1) * dim / cells}; }
    int cell(int index) const { return ((index + 1) * cells - 1) / dim; }

    Counts totals(Span rows, Span cols, const uint8_t* reads, const uint8_t* writes) const {
        Counts result;
        for (int y = rows.begin; y < rows.end; ++y) {
            for (int x = cols.begin; x < cols.end; ++x) {
                result.reads += reads[y * dim + x];
                result.writes += writes[y * dim + x];
            }
        }
        return result;
    }
};
