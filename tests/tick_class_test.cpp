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

static_assert(Match(rows,same));
static_assert(!Match(rows,shorter));
static_assert(!Match(rows,longer));
static_assert(!Match(rows,reordered));
static_assert(!Match(rows,renamed));
}  // namespace

int main() { return 0; }
