#ifndef CIRSAT_AAG_AIG_H
#define CIRSAT_AAG_AIG_H

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace AAG {
constexpr uint32_t NO_INPUT = 0xffffffff;
constexpr uint32_t HAVE_INV = 0xfffffffe;
constexpr uint32_t HAVE_NO_INV = 0xfffffffd;

using GateId = uint32_t;

class Gate
{
  public:
    bool is_input() const
    {
        return m_inputs[0] == NO_INPUT;
    }
    bool is_output() const
    {
        return m_outputs.size() == 1 && ( m_outputs[0] == HAVE_INV || m_outputs[0] == HAVE_NO_INV );
    }

    const uint32_t& get_id() const
    {
        return m_id;
    }
    uint32_t& id()
    {
        return m_id;
    }

    const std::array<GateId, 2u>& get_inputs() const
    {
        return m_inputs;
    }
    std::array<GateId, 2u>& inputs()
    {
        return m_inputs;
    }

    const std::vector<GateId>& get_outputs() const
    {
        return m_outputs;
    }
    std::vector<GateId>& outputs()
    {
        return m_outputs;
    }

  private:
    uint32_t m_id{ NO_INPUT };
    // Each input literal packs the gate ID and an inversion bit.
    std::array<GateId, 2u> m_inputs{ NO_INPUT, NO_INPUT };
    // Primary outputs store a polarity marker in place of a fanout ID.
    std::vector<GateId> m_outputs;
};

class AigGraph
{
  public:
    GateId add_input( const uint32_t& temp );
    GateId add_output( const uint32_t& temp );
    GateId add_gate( const uint32_t& output, const uint32_t& input1, const uint32_t& input2 );

  public:
    const Gate& get_gate( GateId n ) const
    {
        return m_gates[n];
    }
    Gate& gate( GateId n )
    {
        return m_gates[n];
    }

    size_t num_fanin( GateId n ) const
    {
        return m_gates[n].get_inputs().size();
    }
    size_t num_fanout( GateId n ) const
    {
        return m_gates[n].get_outputs().size();
    }

    uint32_t get_numG()
    {
        return m_gates.size();
    }
    uint32_t get_numPI()
    {
        return m_inputs.size();
    }
    uint32_t get_numPO()
    {
        return m_outputs.size();
    }

    const std::vector<GateId>& get_inputs() const
    {
        return m_inputs;
    }
    std::vector<GateId>& inputs()
    {
        return m_inputs;
    }

    const std::vector<GateId>& get_outputs() const
    {
        return m_outputs;
    };
    std::vector<GateId>& outputs()
    {
        return m_outputs;
    }

    const std::vector<Gate>& get_gates() const
    {
        return m_gates;
    }
    std::vector<Gate>& gates()
    {
        return m_gates;
    }

    void printf_graph();

  private:
    std::vector<Gate> m_gates;
    std::vector<GateId> m_inputs;
    std::vector<GateId> m_outputs;
};
} // namespace AAG
#endif
