#ifndef CIRSAT_AAG_PARSER_H
#define CIRSAT_AAG_PARSER_H

#include "aag_aig.h"
#include <iosfwd>
namespace AAG {
class Parser
{
  public:
    bool parse( std::istream& is, AigGraph& graph );
};
} // namespace AAG
#endif
