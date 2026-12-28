#include <sofab/sofab.hpp>

int main()
{
    sofab::OStreamInline<16> os;
    os.write(1, 42u);
    return os.bytesUsed() == 2 ? 0 : 1;
}
