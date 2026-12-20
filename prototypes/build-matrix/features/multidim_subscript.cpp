// operator[] with two arguments.
struct Grid {
    int operator[](int row, int column) const { return row * 10 + column; }
};

int main() {
    Grid grid;
    return grid[2, 3] == 23 ? 0 : 1;
}
