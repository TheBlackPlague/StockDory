//
// Copyright (c) 2023-2026 Shaheryar Sohail and Lee Durbin
// SPDX-License-Identifier: AGPL-3.0-only
//

#ifndef STOCKDORY_POLICY_H
#define STOCKDORY_POLICY_H

#include "SEE.h"

namespace StockDory
{

    template<Side Us, bool CaptureOnly = false>
    class Policy
    {

        static uint16_t MvvLva(const PieceType victim, const PieceType attacker)
        {
            // ReSharper disable once CppVariableCanBeMadeConstexpr
            const Array<uint16_t, 5> value {
                PolicyVictimValuePawn, PolicyVictimValueKnight, PolicyVictimValueBishop,
                PolicyVictimValueRook, PolicyVictimValueQueen
            };

            return value[victim] + (King - attacker);
        }

        // Reserving the 8 upper bits for the index to be used for fast sorting
        constexpr static int32_t MaximumScore = std::numeric_limits<int32_t>::max() >> 8;

        constexpr static int32_t PromotionMultiplier = 100000;

        constexpr static Array<uint8_t, 5> PromotionFactor = {
            0, //   Pawn
            3, // Knight
            1, // Bishop
            2, //   Rook
            4  //  Queen
        };

        const Board& Board;

        const Move KillerOne;
        const Move KillerTwo;

        const        HTable&        History;
        const CaptureHTable& CaptureHistory;

        const BitBoard Threats;

        const PSQTable& Continuation1;
        const PSQTable& Continuation2;
        const PSQTable& Continuation4;

        const Move TTMove;

        public:
        Policy(
            const StockDory::Board& board,
            const Move killerOne,
            const Move killerTwo,
            const HTable&  history,
            const CaptureHTable& captureHistory,
            const BitBoard threats,
            const PSQTable& continuation1,
            const PSQTable& continuation2,
            const PSQTable& continuation4,
            const Move tt
        ) : Board(board), KillerOne(killerOne), KillerTwo(killerTwo), History(history), CaptureHistory(captureHistory),
            Threats(threats), Continuation1(continuation1), Continuation2(continuation2), Continuation4(continuation4),
            TTMove(tt) {}

        template<PieceType Type, PieceType Promotion = NAPT>
        int32_t Score(const Move move) const
        {
            // Policy:
            //
            // The categories below give a rough idea of how the score is calculated for move ordering, but in practical
            // terms, the score isn't as categorical and there are overlaps between the categories (e.g. a good capture
            // can appear before a promotion):
            //
            // - Transposition Table Move
            // - Promotions
            // - Good Captures (SEE >= 0)
            // - Good Quiet Moves
            //   - Killer Moves
            //   - Good History Moves
            // - Bad Captures (SEE < 0)
            // - Bad Quiet Moves
            //   - Bad History Moves

            if (move == TTMove) return MaximumScore;

            int32_t score = 0;

            if (Promotion != NAPT) score += PromotionFactor[Promotion] * PromotionMultiplier;

            if (CaptureOnly || move.Capture()) {
                const bool goodCapture = SEE::Accurate(Board, move, PolicyGoodCaptureSEEThreshold);
                const auto targetPiece = move.EnPassant() ? Pawn : Board[move.To()].Type();

                score += MvvLva(targetPiece, Type) * (goodCapture ? PolicyGoodCaptureMultiplier : 1);
                score += CaptureHistory[Us][Type][move.To()][targetPiece];

                return score;
            }

            if (Promotion != NAPT) return score;

            if (move.SameIdentity(KillerOne)) score += PolicyKillerOneBonus;
            if (move.SameIdentity(KillerTwo)) score += PolicyKillerTwoBonus;

            const int64_t history = History      [Get(Threats, move.From())][Get(Threats, move.To())]
                                                 [Us][Type][move.To()] * PolicyHistoryWeight
                                  + Continuation1[Us][Type][move.To()] * PolicyContinuation1Weight
                                  + Continuation2[Us][Type][move.To()] * PolicyContinuation2Weight
                                  + Continuation4[Us][Type][move.To()] * PolicyContinuation4Weight;

            constexpr int64_t weight = PolicyHistoryWeight
                                     + PolicyContinuation1Weight
                                     + PolicyContinuation2Weight
                                     + PolicyContinuation4Weight;

            score += history * PolicyQuietScaleN / (weight * PolicyQuietScaleD);

            return score;
        }

    };

} // StockDory

#endif //STOCKDORY_POLICY_H
