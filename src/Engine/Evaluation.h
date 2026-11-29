//
// Copyright (c) 2023-2026 Shaheryar Sohail and Lee Durbin
// SPDX-License-Identifier: AGPL-3.0-only
//

#ifndef STOCKDORY_EVALUATION_H
#define STOCKDORY_EVALUATION_H

#include <cstdlib>
#include <iostream>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <MantaRay/MantaRay.h>

#include "../Backend/ThreadPool.h"
#include "../Backend/Type/Color.h"
#include "../Backend/Type/Piece.h"
#include "../Backend/Type/Square.h"

#include "Common.h"
#include "Model/NeuralNetworkBinary.h"

namespace StockDory
{

    // Architecture:
    namespace Networks
    {

        template<size_t Hidden, bool SquaredActivation = true>
        constexpr auto PerspectiveBase768()
        {
            using namespace MantaRay;

            auto [stm, ntm] = Input<Chess768>();

            const auto l0 = Affine(768, Hidden, Weights<i16>(255, Clip(1.98)), Biases<i16>(255, Clip(1.98)));
            const auto l1 = SquaredActivation ?
                Affine(2 * Hidden, 1, Weights<i16>(64, Clip(1.98)), Biases<i16>(255 * 64), DivideBy(255)) :
                Affine(2 * Hidden, 1, Weights<i16>(64, Clip(1.98)), Biases<i16>(255 * 64)               ) ;

            const auto yStm = SquaredActivation ? SquaredClippedReLU(l0(stm)) : ClippedReLU(l0(stm));
            const auto yNtm = SquaredActivation ? SquaredClippedReLU(l0(ntm)) : ClippedReLU(l0(ntm));

            const auto yConcat = Concat(yStm, yNtm);

            const auto y = l1(yConcat);

            return Output(y, 400);
        }

        constexpr auto Eclipse() { return PerspectiveBase768<1536>(); }

    } // Networks

    static_assert(
        Pawn   == std::to_underlying(MantaRay::Piece::Pawn  ) &&
        Knight == std::to_underlying(MantaRay::Piece::Knight) &&
        Bishop == std::to_underlying(MantaRay::Piece::Bishop) &&
        Rook   == std::to_underlying(MantaRay::Piece::Rook  ) &&
        Queen  == std::to_underlying(MantaRay::Piece::Queen ) &&
        King   == std::to_underlying(MantaRay::Piece::King  )
    );

    static_assert(White == MantaRay::White && Black == MantaRay::Black);

    template<typename T>
    struct NetworkBoardView
    {

        const T& Board;

        MantaRay::u64 Pieces(const MantaRay::u08 side, const MantaRay::Piece piece) const
        {
            return Board.PieceBoard(static_cast<Piece>(piece), static_cast<Color>(side));
        }

        MantaRay::u08 SideToMove() const { return Board.ColorToMove(); }

    };

    class AccumulatorDelta
    {

        MantaRay::PieceDelta Internal {};

        friend class Evaluation;

        public:
        [[clang::always_inline]]
        void Remove    (const Piece piece, const Color color, const Square sq)
        {
            Internal.Remove(static_cast<MantaRay::Piece>(piece), color, sq);
        }

        [[clang::always_inline]]
        void Insert    (const Piece piece, const Color color, const Square sq)
        {
            Internal.Insert(static_cast<MantaRay::Piece>(piece), color, sq);
        }

        [[clang::always_inline]]
        void Transition(const Piece piece, const Color color, const Square from, const Square to)
        {
            Internal.Move(static_cast<MantaRay::Piece>(piece), color, from, to);
        }

    };

    class Evaluation
    {

        using Network = MantaRay::Network<Networks::Eclipse>;

        // Defaults to lazy updates
        using Stack = MantaRay::AccumulatorStack<Networks::Eclipse, MaxDepth + 1>;

        static inline Network NN;

        [[maybe_unused]]
        static inline const bool NetworkLoaded = [] -> bool
        {
            const MantaRay::LoadResult result = NN.Load(std::as_bytes(std::span(_NeuralNetworkBinaryData)));

            if (!result) {
                std::cerr << "ERROR: Failed to load the embedded neural network: " << result.Message()
                          << " (tensor " << result.Tensor << ", index " << result.Index << ")" << std::endl;
                std::abort();
            }

            return true;
        }();

        static inline std::vector<Stack> ThreadLocalStack;

        public:
        static constexpr std::string_view Name() { return "Eclipse"; }

        static void Initialize()
        {
            const size_t threadCount = ThreadPool.Size();

            ThreadLocalStack.clear();
            ThreadLocalStack.reserve(threadCount);

            for (size_t i = 0; i < threadCount; i++) ThreadLocalStack.emplace_back(NN);
        }

        template<typename T>
        static void Reset(const T& board, const size_t threadId = 0)
        {
            Stack& stack = ThreadLocalStack[threadId];

            stack.Reset(NetworkBoardView { board });
        }

        template<typename T>
        [[clang::always_inline]]
        static void Push(const AccumulatorDelta& delta, const T& after, const size_t threadId = 0)
        {
            Stack& stack = ThreadLocalStack[threadId];

            stack.Push(delta.Internal, NetworkBoardView { after });
        }

        [[clang::always_inline]]
        static void Pop(const size_t threadId = 0)
        {
            Stack& stack = ThreadLocalStack[threadId];

            stack.Pop();
        }

        template<typename T>
        [[clang::always_inline]]
        static Score Evaluate(const T& board, const size_t threadId = 0)
        {
            Stack& stack = ThreadLocalStack[threadId];

            return stack.Evaluate(NetworkBoardView { board });
        }

    };

} // StockDory

#endif //STOCKDORY_EVALUATION_H
