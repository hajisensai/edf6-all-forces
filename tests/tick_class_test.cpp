#include "../src/tick_class.h"

namespace {
using namespace crew::tickclass;
struct Entry { const char* function; };

constexpr Row rows[]={{"A",Class::kMain},{"frame::B",Class::kWorker}};
constexpr Entry same[]={{"A"},{"frame::B"}};
constexpr Entry shorter[]={{"A"}};
constexpr Entry longer[]={{"A"},{"frame::B"},{"C"}};
constexpr Entry reordered[]={{"frame::B"},{"A"}};
constexpr Entry renamed[]={{"A"},{"B"}};

static_assert(FirstBadRow(rows,same)==0);
static_assert(FirstBadRow(rows,shorter)==2);
static_assert(FirstBadRow(rows,longer)==3);
static_assert(FirstBadRow(rows,reordered)==1);
static_assert(FirstBadRow(rows,renamed)==2);
}  // namespace

int main() { return 0; }
