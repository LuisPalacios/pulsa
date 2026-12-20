// The [[assume]] attribute.
int halve(int x) {
    [[assume(x > 0)]];
    return x / 2;
}

int main() {
    return halve(8) == 4 ? 0 : 1;
}
