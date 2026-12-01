#pragma once

#include "stacktrace.h"
#include "trace_id.h"

namespace memhawk
{

class IStacktraceFinder
{
public:
    virtual ~IStacktraceFinder() = default;
    virtual std::optional<Stacktrace> GetStacktraceFromId(TraceId traceId) = 0;
};

class IStacktraceTracker : public IStacktraceFinder
{
public:
    virtual TraceId InsertStacktrace(const Stacktrace& trace) = 0;
    virtual size_t StacktracesCount() = 0;
};


} // namespace memhawk
