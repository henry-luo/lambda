int dead_external_fixture();
// dead_external_fixture() was the old implementation.
static int dead_dependency_fixture() {
    return 1;
}

int dead_external_fixture() {
    return dead_dependency_fixture();
}

extern "C" {
int* dead_pointer_fixture();
int* dead_pointer_fixture() {
    return nullptr;
}
}

class FunctionFixture {
public:
    int dead_qualified_fixture() const;
};

int FunctionFixture::dead_qualified_fixture() const {
    return 3;
}

int dead_recursive_fixture(int n) {
    return n ? dead_recursive_fixture(n - 1) : 0;
}

int dead_suppression_neighbor_fixture() {
    return 4;
}

static int live_dependency_fixture() {
    return 2;
}

int live_external_fixture() {
    return live_dependency_fixture();
}

int live_catalog_fixture() {
    return 5;
}

int live_dynamic_fixture() {
    return 6;
}

const char* lookup_fixture_name() {
    return R"(live_dynamic_fixture)";
}

int live_mangled_export_fixture() {
    return 7;
}

int live_marked_fixture() { // UNUSED_FUNCTION_OK: dead_suppression_neighbor_fixture is unrelated
    return 8;
}

__attribute__((constructor))
static void live_startup_fixture() {}

int live_conditional_fixture() {
    return 9;
}

int live_cross_file_fixture() {
    return 10;
}

int main() {
#if defined(FIXTURE_ALTERNATE_PLATFORM)
    return live_conditional_fixture();
#else
    return lookup_fixture_name()[0] + live_external_fixture();
#endif
}
