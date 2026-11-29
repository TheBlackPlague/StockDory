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

        constexpr static Array<uint16_t, 7, 7> MvvLva = {{
            {2005, 2004, 2003, 2002, 2001, 2000, 0000},
            {3005, 3004, 3003, 3002, 3001, 3000, 0000},
            {4005, 4004, 4003, 4002, 4001, 4000, 0000},
            {5005, 5004, 5003, 5002, 5001, 5000, 0000},
            {6005, 6004, 6003, 6002, 6001, 6000, 0000},
            {7005, 7004, 7003, 7002, 7001, 7000, 0000},
            {0000, 0000, 0000, 0000, 0000, 0000, 0000}
        }};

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

        public:
        constexpr static int32_t GoodTacticalThreshold = 5 * HistoryLimit;

        static_assert(
            HistoryLimit + HistoryLimit / 2 + 3 * HistoryLimit < GoodTacticalThreshold,
            "Good tactical moves must score above every quiet move"
        );

        private:
        const Board& Board;

        const Move KillerOne;
        const Move KillerTwo;

        const HTable& History;

        const HTable& Counter ;
        const HTable& Followup;

        const CaptureHTable& CaptureHistory;

        public:
        Policy(
            const StockDory::Board& board,
            const Move killerOne,
            const Move killerTwo,
            const HTable&  history,
            const HTable&  counter,
            const HTable& followup,
            const CaptureHTable& captureHistory
        ) : Board(board), KillerOne(killerOne), KillerTwo(killerTwo), History(history), Counter(counter),
            Followup(followup), CaptureHistory(captureHistory) {}

        template<PieceType Type, PieceType Promotion = NAPT>
        int32_t Score(const Move move) const
        {
            // Policy:
            //
            // The categories below give a rough idea of how the score is calculated for move ordering, but in practical
            // terms, the score isn't as categorical and there are overlaps between the categories (e.g. a good capture
            // can appear before a promotion):
            //
            // - Promotions
            // - Good Captures (SEE >= 0)
            // - Good Quiet Moves
            //   - Killer Moves
            //   - Good History Moves
            // - Bad Captures (SEE < 0)
            // - Bad Quiet Moves
            //   - Bad History Moves

            int32_t score = 0;

            if (Promotion != NAPT) score += PromotionFactor[Promotion] * PromotionMultiplier;

            if (CaptureOnly || move.Capture()) {
                const bool goodCapture = SEE::Accurate(Board, move, 0);
                const auto targetPiece = move.EnPassant() ? Pawn : Board[move.To()].Type();

                score += MvvLva[targetPiece][Type] * (goodCapture ? 20 : 1);
                score += CaptureHistory[Us][Type][move.To()][targetPiece];

                return score;
            }

            if (Promotion != NAPT) return score;

            if (move.SameIdentity(KillerOne)) score += HistoryLimit    ;
            if (move.SameIdentity(KillerTwo)) score += HistoryLimit / 2;

            score += History [Us][Type][move.To()];
            score += Counter [Us][Type][move.To()];
            score += Followup[Us][Type][move.To()];

            return score;
        }

    };

} // StockDory

#endif //STOCKDORY_POLICY_H
