// A static operator().
struct Add {
    static int operator()(int a, int b) { return a + b; }
};

int main() {
    return Add{}(2, 3) == 5 ? 0 : 1;
}
