/**
 * @file aiger_reader.hpp
 * @brief Template-based Parser of AIG
 * @author Haonan Wei
 * @author Zhufei Chu
 */

#ifndef CIRSAT_AIGER_READER_HPP
#define CIRSAT_AIGER_READER_HPP

#include "aig.hpp"
#include <lorina/aiger.hpp>
#include <stdexcept>

namespace cirsat {

template <typename Ntk> class aiger_reader : public lorina::aiger_reader
{
  public:
    explicit aiger_reader( Ntk& ntk ) : _ntk( ntk )
    {
    }

    void process_outputs() const
    {
        for ( const auto lit : outputs )
        {
            if ( ( lit >> 1 ) >= _ntk.get_gates().size() )
                throw std::invalid_argument( "Output refers to an undefined AIG gate" );
            auto gate = _ntk.get_gates()[lit >> 1];
            if ( lit & 1 )
            {
                gate = _ntk.create_not( gate );
            }
            _ntk.create_po( gate );
        }
    }

    void on_header( uint64_t, uint64_t num_inputs, uint64_t num_latches, uint64_t num_outputs,
                    uint64_t num_ands ) const override
    {
        if ( num_latches != 0 )
            throw std::invalid_argument( "Only combinational AIGER circuits are supported" );
        outputs.clear();

        _ntk.set_num_pis( static_cast<uint32_t>( num_inputs ) );
        _ntk.set_num_pos( static_cast<uint32_t>( num_outputs ) );
        _ntk.set_num_gates( static_cast<uint32_t>( num_ands ) );
        _ntk.add_gate( gate( 0 ) );

        /* create primary inputs (pi) */
        for ( auto i = 0u; i < num_inputs; ++i )
        {
            _ntk.create_pi();
        }
    }

    void on_input( unsigned index, unsigned lit ) const override
    {
        if ( lit != 2u * ( index + 1u ) )
            throw std::invalid_argument( "AIG inputs must have consecutive indices" );
    }

    void on_and( unsigned index, unsigned left_lit, unsigned right_lit ) const override
    {
        if ( index != _ntk.get_gates().size() || ( left_lit >> 1 ) >= index || ( right_lit >> 1 ) >= index )
            throw std::invalid_argument( "Expected topologically ordered AIG gates" );

        auto left = _ntk.get_gates()[left_lit >> 1];
        if ( left_lit & 1 )
        {
            left = _ntk.create_not( left );
        }

        auto right = _ntk.get_gates()[right_lit >> 1];
        if ( right_lit & 1 )
        {
            right = _ntk.create_not( right );
        }

        _ntk.create_and( left, right );
        if ( _ntk.get_gates().size() == _ntk.get_num_gates() + _ntk.get_num_pis() + 1 )
        {
            process_outputs();
        }
    }

    void on_output( unsigned index, unsigned lit ) const override
    {
        (void)index;

        outputs.push_back( lit );
        // With no AND gates, there will be no on_and callback to finish the outputs.
        if ( _ntk.get_num_gates() == 0 && outputs.size() == _ntk.get_num_pos() )
        {
            process_outputs();
        }
    }

  private:
    Ntk& _ntk;
    mutable std::vector<unsigned> outputs;
};

} // namespace cirsat

#endif // CIRSAT_AIGER_READER_HPP
