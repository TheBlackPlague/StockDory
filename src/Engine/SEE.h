//
// Copyright (c) 2023-2026 Shaheryar Sohail and Lee Durbin
// SPDX-License-Identifier: AGPL-3.0-only
//

#ifndef STOCKDORY_SEE_H
#define STOCKDORY_SEE_H

#include "Board.h"
#include "TunableParameter.h"

namespace StockDory
{

    class SEE
    {

        static uint16_t Value(const PieceType type)
        {
            // ReSharper disable once CppVariableCanBeMadeConstexpr
            const Array<uint16_t, 7> value {
                SEEValuePawn, SEEValueKnight, SEEValueBishop, SEEValueRook, SEEValueQueen, 30000, 0
            };

            return value[type];
        }

        public:
        static bool Accurate(const Board& board, const Move move, const int32_t threshold)
        {
            if (move.Promotion() != NAPT || move.EnPassant() || move.Castling()) return true;

            const Square from = move.From();
            const Square to   = move.  To();

            int32_t value = Value(board[to].Type()) - threshold;
            if (value < 0) return false;

            value -= Value(board[from].Type());
            if (value >= 0) return true;

            const BitBoard diagonal = board.PieceBoard<White>(Bishop) | board.PieceBoard<Black>(Bishop) |
                                      board.PieceBoard<White>(Queen ) | board.PieceBoard<Black>(Queen ) ;
            const BitBoard straight = board.PieceBoard<White>(Rook  ) | board.PieceBoard<Black>(Rook  ) |
                                      board.PieceBoard<White>(Queen ) | board.PieceBoard<Black>(Queen ) ;

            BitBoard occ = board.Occupied() ^ FromSquare(from);
            BitBoard att = board.Attackers(to, occ);

            Side ctm = Opposite(board.SideToMove());
            while (true) {
                att &= occ;

                const BitBoard us = att & board[ctm];
                if (!us) break;

                PieceType type;
                for (type = Pawn; type < King; type = Next(type)) if (us & board.PieceBoard(type, ctm)) break;

                ctm = Opposite(ctm);

                value = -value - 1 - Value(type);
                if (value >= 0) {
                    if (type == King && att & board[ctm]) ctm = Opposite(ctm);

                    break;
                }

                Clear(occ, ToSquare(us & board.PieceBoard(type, Opposite(ctm))));

                if (type == Pawn || type == Bishop || type == Queen) {
                    att |= AttackTable::Bishop(move.To(), occ) & diagonal;
                }
                if (type == Rook || type == Queen) {
                    att |= AttackTable::Rook  (move.To(), occ) & straight;
                }
            }

            return ctm != board.SideToMove();
        }

    };

} // StockDory

#endif //STOCKDORY_SEE_H
