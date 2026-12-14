// VERBATIM PluginProcessor.cpp lines 7-13
namespace
{
bool finiteValue(double x) noexcept
{
    return (std::bit_cast<uint64_t>(x) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}
}
