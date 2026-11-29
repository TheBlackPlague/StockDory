//
// Copyright (c) 2023-2026 Shaheryar Sohail and Lee Durbin
// SPDX-License-Identifier: AGPL-3.0-only
//

#ifndef STOCKDORY_MOVELIST_H
#define STOCKDORY_MOVELIST_H

#include <algorithm>
#include <iterator>
#include <type_traits>
#include <utility>
#include <variant>

#include "MoveGenerator.h"
#include "Policy.h"

namespace StockDory
{

    template<Side Us, Ordering Ordering = Unordered, MoveSet Set = AllMoves>
    class MoveList
    {

        using OrderingPolicy = Policy<Us, Set == CaptureMoves>;

        constexpr static bool Staged = Ordering == Ordered && Set == AllMoves;

        enum Stage : uint8_t
        {

            TT,
            GoodTactical,
            Remaining

        };

        struct OrderedMove
        {

            int32_t Score;
            Move    Move ;

        };

        using Entry = std::conditional_t<Ordering == Ordered, OrderedMove, Move>;

        struct StagedState
        {

            const Board&    Board ;
            OrderingPolicy  Policy;
            GenerationMasks Masks ;

            Move TTMove;

            Stage   Stage    = TT;
            uint8_t Cursor   =  0;
            uint8_t Tactical =  0;

        };

        Array<Entry, MaxMove> Internal;

        uint8_t Size   = 0;
        uint8_t Handed = 0;

        NO_UNIQUE_ADDRESS
        std::conditional_t<Staged, StagedState, std::monostate> State;

        public:
        struct IndexedMove
        {

            uint8_t Index;
            Move    Move ;

            // ReSharper disable once CppNonExplicitConversionOperator
            operator StockDory::Move() const { return Move; }

        };

        class Iterator
        {

            MoveList& List;

            Move Current;

            public:
            explicit Iterator(MoveList& list) : List(list), Current(list.Fetch()) {}

            bool operator !=(const std::default_sentinel_t) const { return static_cast<bool>(Current); }

            IndexedMove operator *() const
            {
                return { .Index = static_cast<uint8_t>(List.Handed - 1), .Move = Current };
            }

            Iterator& operator ++() { Current = List.Fetch(); return *this; }

        };

        explicit MoveList(const Board& board) requires (Ordering == Unordered)
        {
            Emitter<> emitter (*this);

            Generate<Us, Set>(board, emitter);
        }

        explicit MoveList(
            const Board&                  board,
            const uint8_t                   ply,
            const KTable&                killer,
            const HTable&               history,
            const HTable&               counter,
            const HTable&              followup,
            const CaptureHTable& captureHistory
        ) requires (Ordering == Ordered && !Staged)
        {
            const OrderingPolicy policy (
                board, killer[0][ply], killer[1][ply], history, counter, followup, captureHistory
            );

            Emitter<> emitter (*this, policy);

            Generate<Us, Set>(board, emitter);
        }

        explicit MoveList(
            const Board&                  board,
            const uint8_t                   ply,
            const KTable&                killer,
            const HTable&               history,
            const HTable&               counter,
            const HTable&              followup,
            const CaptureHTable& captureHistory,
            const Move                   ttMove = {}
        ) requires (Staged)
        : State {
            .Board  = board,
            .Policy = OrderingPolicy(board, killer[0][ply], killer[1][ply], history, counter, followup, captureHistory),
            .Masks  = board.Masks<Us>(),
            .TTMove = ttMove
        } {}

        uint8_t Count() const { if constexpr (Staged) return Handed; else return Size; }

        Move operator [](const uint8_t index) const requires (Ordering == Unordered) { return Internal[index]; }

        const Move* begin() const requires (Ordering == Unordered) { return Internal.data()       ; }
        const Move* end  () const requires (Ordering == Unordered) { return Internal.data() + Size; }

        Iterator begin() requires (Ordering == Ordered) { return Iterator(*this); }

        // ReSharper disable once CppMemberFunctionMayBeStatic
        std::default_sentinel_t end() const requires (Ordering == Ordered) { return {}; }

        private:
        Move Fetch() requires (Ordering == Ordered)
        {
            const Move move = Select();

            Handed += static_cast<bool>(move);

            return move;
        }

        Move Select() requires (Ordering == Ordered)
        {
            if constexpr (!Staged) return Handed < Size ? Next(Handed, Size).Move : Move {};
            else {
                StagedState& state = State;

                switch (state.Stage) {
                    case TT:
                        if (!Handed && state.TTMove && Legal(state.TTMove)) return state.TTMove;

                        GenerateStage<TacticalMoves>();

                        state.Tactical = Size;
                        state.Stage    = GoodTactical;
                        [[fallthrough]];
                    case GoodTactical:
                        if (state.Cursor < state.Tactical &&
                            Next(state.Cursor, state.Tactical).Score >= OrderingPolicy::GoodTacticalThreshold)
                            return Internal[state.Cursor++].Move;

                        GenerateStage<QuietMoves>();

                        state.Stage = Remaining;
                        [[fallthrough]];
                    case Remaining:
                        return state.Cursor < Size ? Next(state.Cursor++, Size).Move : Move {};

                    default: std::unreachable();
                }
            }
        }

        [[clang::always_inline]]
        OrderedMove& Next(const uint8_t sorted, const uint8_t end) requires (Ordering == Ordered)
        {
            int32_t best = Internal[sorted].Score << 8 | (MaxMove - sorted);
            for (uint8_t i = sorted + 1; i < end; i++) best = std::max(best, Internal[i].Score << 8 | (MaxMove - i));

            const uint8_t index = MaxMove - (best & 0xFF);

            std::swap(Internal[index], Internal[sorted]);

            return Internal[sorted];
        }

        template<MoveSet Subset>
        void GenerateStage() requires (Staged)
        {
            Emitter<> emitter (*this, State.Policy);

            GenerateFrom<Us, Subset>(State.Board, State.Masks, BBFilled, emitter);
        }

        bool Legal(const Move move) requires (Staged)
        {
            Emitter<true> probe (*this);

            GenerateFrom<Us, AllMoves>(State.Board, State.Masks, FromSquare(move.From()), probe);

            return probe.Found;
        }

        template<bool Probe = false>
        class Emitter
        {

            MoveList& List;

            Entry* Cursor;

            const OrderingPolicy* Policy = nullptr;

            public:
            bool Found = false;

            explicit Emitter(MoveList& list) requires (Ordering == Unordered || Probe)
            : List(list), Cursor(list.Internal.data() + list.Size) {}

            Emitter(MoveList& list, const OrderingPolicy& policy) requires (!Probe)
            : List(list), Cursor(list.Internal.data() + list.Size), Policy(&policy) {}

            ~Emitter() { if constexpr (!Probe) List.Size = static_cast<uint8_t>(Cursor - List.Internal.data()); }

            [[clang::always_inline]]
            void PawnMoves(const PawnTargets& targets)
            {
                const BitBoard movers = Shift<Down    <Us>>(                targets.Single ) |
                                        Shift<Down    <Us>>(Shift<Down<Us>>(targets.Double)) |
                                        Shift<DownEast<Us>>(                targets.West   ) |
                                        Shift<DownWest<Us>>(                targets.East   ) |
                                        targets.EnPassantFrom                                ;

                for (const Square from : Squares(movers)) {
                    const BitBoard pawn = FromSquare(from);

                    const BitBoard captures = Shift<UpWest<Us>>(pawn) & targets.West |
                                              Shift<UpEast<Us>>(pawn) & targets.East ;

                    const BitBoard single = Shift<Up<Us>>(              pawn ) & targets.Single;
                    const BitBoard twice  = Shift<Up<Us>>(Shift<Up<Us>>(pawn)) & targets.Double;

                    const BitBoard passant = Get(targets.EnPassantFrom, from) ?
                                             FromSquare(targets.EnPassantTo) : BBDefault;

                    for (const Square to : Squares(captures | single | twice | passant)) {
                        const bool capture = Get(captures, to);

                             if (Get(LastRank<Us>   , to)) EmitPromotions(from, to, capture);

                        else if (Get(passant        , to)) Emit<Pawn>(from, to, MoveFlag::EnPassant );
                        else if (Get(twice          , to)) Emit<Pawn>(from, to, MoveFlag::DoublePush);
                        else if (capture                 ) Emit<Pawn>(from, to, MoveFlag::Capture   );
                        else                               Emit<Pawn>(from, to, MoveFlag::Base      );
                    }
                }
            }

            template<PieceType Type>
            [[clang::always_inline]]
            void PieceMoves(const Square from, const BitBoard quiets, const BitBoard captures)
            {
                for (const Square to : Squares(quiets | captures))
                    Emit<Type>(from, to, Get(captures, to) ? MoveFlag::Capture : MoveFlag::Base);
            }

            [[clang::always_inline]]
            void KingMoves(const Square from, const BitBoard quiets, const BitBoard captures, const BitBoard castles)
            {
                for (const Square to : Squares(quiets | captures | castles)) {
                         if (Get(castles , to)) EmitCastle(from, to);

                    else if (Get(captures, to)) Emit<King>(from, to, MoveFlag::Capture);
                    else                        Emit<King>(from, to, MoveFlag::Base   );
                }
            }

            private:
            template<PieceType Type, PieceType Promotion = NAPT>
            [[clang::always_inline]]
            void Emit(const Square from, const Square to, const MoveFlag flag)
            {
                const Move move (from, to, flag);

                if constexpr (Probe) Found |= move == List.State.TTMove;
                else if constexpr (Ordering == Ordered) {
                    if constexpr (Staged) if (move == List.State.TTMove) return;

                    *Cursor++ = { Policy->template Score<Type, Promotion>(move), move };
                }
                else *Cursor++ = move;
            }

            [[clang::always_inline]]
            void EmitPromotions(const Square from, const Square to, const bool capture)
            {
                Emit<Pawn, Queen >(from, to, capture ? MoveFlag::QueenCapturePromotion  : MoveFlag::QueenPromotion );
                Emit<Pawn, Knight>(from, to, capture ? MoveFlag::KnightCapturePromotion : MoveFlag::KnightPromotion);
                Emit<Pawn, Rook  >(from, to, capture ? MoveFlag::RookCapturePromotion   : MoveFlag::RookPromotion  );
                Emit<Pawn, Bishop>(from, to, capture ? MoveFlag::BishopCapturePromotion : MoveFlag::BishopPromotion);
            }

            [[clang::always_inline]]
            void EmitCastle(const Square from, const Square rookFrom)
            {
                if (rookFrom > from) Emit<King>(from, MakeSquare(6, RankOf(from)), MoveFlag::KingCastle );
                else                 Emit<King>(from, MakeSquare(2, RankOf(from)), MoveFlag::QueenCastle);
            }

        };

    };

} // StockDory

#endif //STOCKDORY_MOVELIST_H
