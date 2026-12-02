#include "direct_block.h"
#include "tls_plugin.h"

#include <cstdint>

namespace
{

using itest::workload::DirectBlock;
using itest::workload::FailInLibrary;
using itest::workload::TlsPluginCounts;

constexpr size_t kTlsSize = 1543;
constexpr uint8_t kTlsPattern = 0x7D;

class TlsBlock
{
public:
    explicit TlsBlock(TlsPluginCounts& counts) : m_counts(counts), m_block(DirectBlock::Make(kTlsSize, kTlsPattern))
    {
        if (!m_block.Check())
        {
            FailInLibrary("tls_plugin: the TLS constructor could not allocate a patterned block\n");
        }
        m_counts.constructed.fetch_add(1, std::memory_order_relaxed);
    }

    ~TlsBlock()
    {
        if (!m_block.Release())
        {
            FailInLibrary("tls_plugin: the TLS block changed before thread exit\n");
        }
        m_counts.destroyed.fetch_add(1, std::memory_order_relaxed);
    }

    TlsBlock(const TlsBlock&) = delete;
    TlsBlock& operator=(const TlsBlock&) = delete;

    bool Check() const
    {
        return m_block.Check();
    }

private:
    TlsPluginCounts& m_counts;
    DirectBlock m_block;
};

} // namespace

extern "C" [[gnu::visibility("default")]] bool TouchTlsPlugin(itest::workload::TlsPluginCounts* counts)
{
    [[gnu::tls_model("global-dynamic")]] thread_local TlsBlock block(*counts);
    return block.Check();
}
