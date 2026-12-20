//
// Copyright (c) 2023-2026 Shaheryar Sohail and Lee Durbin
// SPDX-License-Identifier: AGPL-3.0-only
//

#ifndef STOCKDORY_EVALUATION_H
#define STOCKDORY_EVALUATION_H

#include <array>
#include <bit>
#include <cstdlib>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

#include <MantaRay/MantaRay.h>

#include "Model/NeuralNetworkBinary.h"

#include "Board.h"
#include "TunableParameter.h"

#ifndef STOCKDORY_NETWORK_NAME
#define STOCKDORY_NETWORK_NAME "Stockfish 15"
#endif

namespace StockDory
{

    // Architecture:
    //
    // Stockfish 15's network (HalfKAv2_hm, 8 PSQT buckets, 8 layer stacks):
    //
    //   FT   : HalfKAv2_hm (22528) -> 1024 (x2 perspectives), i16 weights and biases
    //   PSQT : HalfKAv2_hm (22528) -> 8 (x2 perspectives), i32 weights
    //   L1   : pairwise(clamp(x, 0, 127)) >> 7 -> 1024 -> 16 (15 + 1 skip)
    //   L2   : clamp(L1 >> 6, 0, 127) -> 16 -> 32
    //   L3   : clamp(L2 >> 6, 0, 127) -> 32 -> 1
    //   Out  : ((PSQT[stm] - PSQT[ntm]) / 2 + L3 + L1[15] * 9600 / 8128) / 16
    //
    // That is Stockfish 15's NNUE::evaluate(pos, false). The quantisation factors below make MantaRay's integer
    // pipeline bit-exact with it: accumulator 2^7, pairwise 2^7, L1 127 * 2^13, activations 127 * 2^7,
    // L2 127 * 2^13, L3, skip and PSQT 2^13.
    namespace Networks
    {

        namespace SF15
        {

            using namespace MantaRay;

            using Piece = MantaRay::Piece;

            // HalfKAv2_hm: 32 king buckets, horizontally mirrored such that the king always lands on files e..h,
            // indexed by the king square relative to the perspective. The kings share one piece-square plane.
            constexpr Array<u08, 64> KingBuckets = [] {
                Array<u08, 64> buckets {};

                for (u08 square = 0; square < 64; square++) {
                    const u08 rank = square / 8;
                    const u08 file = square % 8;

                    buckets[square] = static_cast<u08>(4 * (7 - rank) + (file < 4 ? file : 7 - file));
                }

                return buckets;
            }();

            constexpr u32 PieceSquares = 11 * 64;
            constexpr u32 InputDim     = 32 * PieceSquares;

            struct HalfKAv2hmTrigger
            {

                constexpr static u32 KeyCount = 64;

                constexpr static u32 KeyOf(const u08 perspective, const u08 king) noexcept
                {
                    return KingBuckets[king ^ (56 * perspective)] * 2u + ((king & 7) < 4);
                }

                template<typename Board>
                constexpr static u32 Key(const u08 perspective, const Board& board) noexcept
                {
                    return KeyOf(perspective, board.King(perspective));
                }

            };

            struct HalfKAv2hm
            {

                using Trigger = HalfKAv2hmTrigger;
                using Change  = PieceChange;

                constexpr static u32  InputSize  = InputDim;
                constexpr static u32  MaxActive  = 32;
                constexpr static u32  MaxChanges = 4;
                constexpr static bool Shared     = false;
                constexpr static bool Cached     = true;

                constexpr static u32 Index(const u08 perspective, const u32 key, const PieceChange& change) noexcept
                {
                    const u32 bucket = key >> 1;
                    const u32 flip   = 56 * perspective ^ (key & 1 ? 7 : 0);
                    const u32 type   = static_cast<u32>(change.Type);
                    const u32 plane  = change.Type == Piece::King ? 10 : 2 * type + (change.Side != perspective);

                    return bucket * PieceSquares + plane * 64 + (change.Square ^ flip);
                }

                template<typename Board, typename Emit>
                constexpr static void Active(const u08 perspective, const Board& board, Emit&& emit) noexcept
                {
                    const u32 key = Trigger::Key(perspective, board);

                    for (u08 side  = 0; side  < 2; side++)
                    for (u08 piece = 0; piece < 6; piece++) {
                        const Piece type = static_cast<Piece>(piece);

                        u64 bits = board.Pieces(side, type);

                        while (bits) {
                            const u08 square = static_cast<u08>(std::countr_zero(bits));

                            bits &= bits - 1;

                            emit(Index(perspective, key, { .Type = type, .Side = side, .Square = square }));
                        }
                    }
                }

            };

            // Stockfish 15 picks both the PSQT bucket and the layer stack as (pieces - 1) / 4.
            using LayerStack = PieceCountTable<[] {
                Array<u08, 33> buckets {};

                for (u08 pieces = 2; pieces <= 32; pieces++) buckets[pieces] = static_cast<u08>((pieces - 1) / 4);

                return buckets;
            }()>;

            constexpr u32 L1     = 1024;
            constexpr u32 L2     = 16;
            constexpr u32 L3     = 32;
            constexpr u32 Stacks = 8;

            // MantaRay's accumulator kernels work on whole 64-byte lines, so the 8 i32 PSQT lanes are padded to 16:
            // bucket b sits in lane 2b, and the odd lanes hold zeros.
            constexpr u32 PsqtLanes = 2 * Stacks;

            static_assert(LayerStack::Count == Stacks);

        } // SF15

        constexpr auto Stockfish15()
        {
            using namespace MantaRay;
            using namespace SF15;

            using MantaRay::ClippedReLU;

            auto [stm, ntm] = Input<HalfKAv2hm>();

            auto ft   = Affine(InputDim, L1    , Weights<i16>(128), Biases<i16>(128));
            auto psqt = Linear(InputDim, PsqtLanes, Weights<i32>(16384, Clip(64)));

            // The clips (2^20 for PSQT weights, ~2^24 for biases) are far above anything a trained network holds, and
            // let MantaRay prove the output fits i32.
            auto l1 = Affine(L1, Stacks * L2, Weights<i08>(64 * 127      ).RowMajor(), Biases<i32>(8192 * 127, Clip(  16)));
            auto l2 = Affine(L2, Stacks * L3, Weights<i08>(64            ).RowMajor(), Biases<i32>(8192 * 127, Clip(  16)));
            auto l3 = Affine(L3, Stacks     , Weights<i08>(Ratio(64, 127)).RowMajor(), Biases<i32>(8192      , Clip(2048)));

            // Stockfish 15 accumulates in i16, wrapping on overflow.
            auto transformed = [&](const auto& x) {
                return Pairwise(ClippedReLU(Wrap<i16>(ft(x)), 0, 127.0 / 128)) >> 7;
            };

            auto y1 = Select<LayerStack>(l1(Concat(transformed(stm), transformed(ntm))));
            auto y2 = Select<LayerStack>(l2(ClippedReLU(y1 >> 6, 0, 1.0 / 128)));
            auto y3 = Select<LayerStack>(l3(ClippedReLU(y2 >> 6, 0, 1.0 / 128)));

            auto skip     = Divide(Slice(y1, L2 - 1, L2) * 150, 127);
            auto bucket   = [&](const auto& x) { return Slice(Select<LayerStack>(psqt(x)), 0, 1); };
            auto material = Divide(bucket(stm) - bucket(ntm), 2);

            // The positional term must come first: MantaRay numbers the graph depth-first, and the PSQT selection can
            // only be placed in the final pointwise stage when it is numbered after the dense layers.
            return Output(
                (y3 + skip) + material,
                512,
                // The layout the loader below writes the Stockfish 15 network out in:
                Exact(
                    ft  .Biases (),
                    ft  .Weights(),
                    psqt.Weights(),
                    l1  .Weights(),
                    l1  .Biases (),
                    l2  .Weights(),
                    l2  .Biases (),
                    l3  .Weights(),
                    l3  .Biases ()
                )
            );
        }

    } // Networks

    // Stockfish 15 Network Format:
    namespace Stockfish15Format
    {

        using namespace MantaRay;
        using namespace Networks::SF15;

        constexpr u32 Version         = 0x7AF32F20;
        constexpr u32 TransformerHash = 0x7F234CB8 ^ L1 * 2;

        constexpr u32 ArchitectureHash = [] {
            const auto affine = [](const u32 previous, const u32 outputs) {
                u32 hash = 0xCC03DAE4 + outputs;

                hash ^= previous >> 1;
                hash ^= previous << 31;

                return hash;
            };

            const auto clipped = [](const u32 previous) { return 0x538D24C7 + previous; };

            u32 hash = 0xEC42E90D ^ L1 * 2;

            hash = affine (hash, L2);
            hash = clipped(hash    );
            hash = affine (hash, L3);
            hash = clipped(hash    );
            hash = affine (hash, 1 );

            return hash;
        }();

        constexpr u32 NetworkHash = TransformerHash ^ ArchitectureHash;

        // Stockfish pads every dense layer's input to a multiple of 32.
        constexpr s00 L2Padded = 32;
        constexpr s00 L3Padded = 32;

        // Per stack, Stockfish 15 stores: L1 biases, L1 weights, L2 biases, L2 weights, L3 bias, L3 weights.
        constexpr s00 L1Biases  = 0;
        constexpr s00 L1Weights = L1Biases  + L2 * 4;
        constexpr s00 L2Biases  = L1Weights + L2 * L1;
        constexpr s00 L2Weights = L2Biases  + L3 * 4;
        constexpr s00 L3Biases  = L2Weights + L3 * L2Padded;
        constexpr s00 L3Weights = L3Biases  + 4;
        constexpr s00 StackEnd  = L3Weights + L3Padded;

        struct Reader
        {

            std::span<const std::byte> Bytes;
            s00                        Position = 0;
            bool                       Ok       = true;

            u32 Read() noexcept
            {
                const std::span<const std::byte> bytes = Take(4);

                u32 value = 0;

                for (s00 i = 0; i < bytes.size(); i++) value |= u32 { std::to_integer<u08>(bytes[i]) } << 8 * i;

                return value;
            }

            std::span<const std::byte> Take(const s00 count) noexcept
            {
                if (Position + count > Bytes.size()) {
                    Ok = false;

                    return {};
                }

                const std::span<const std::byte> taken = Bytes.subspan(Position, count);

                Position += count;

                return taken;
            }

        };

        struct Converted
        {

            std::vector<std::byte> Bytes;
            std::string_view       Error;

        };

        // Converts a Stockfish 15 network into the MantaRay file layout declared by Networks::Stockfish15().
        inline Converted Convert(const std::span<const std::byte> file)
        {
            const auto fail = [](const std::string_view error) { return Converted { .Error = error }; };

            Reader reader { .Bytes = file };

            if (reader.Read() != Version    ) return fail("unsupported Stockfish network version");
            if (reader.Read() != NetworkHash) return fail("unsupported Stockfish network architecture");

            reader.Take(reader.Read());

            if (reader.Read() != TransformerHash) return fail("unsupported Stockfish feature transformer");

            const std::span<const std::byte> biases  = reader.Take(s00 { L1 } * 2           );
            const std::span<const std::byte> weights = reader.Take(s00 { L1 } * 2 * InputDim);
            const std::span<const std::byte> psqt    = reader.Take(s00 { Stacks } * 4 * InputDim);

            std::vector<std::span<const std::byte>> stacks(Stacks);

            for (auto& stack : stacks) {
                if (reader.Read() != ArchitectureHash) return fail("unsupported Stockfish layer stack");

                stack = reader.Take(StackEnd);
            }

            if (!reader.Ok || reader.Position != file.size()) return fail("bad Stockfish network size");

            Converted converted {};

            std::vector<std::byte>& out = converted.Bytes;

            out.reserve(file.size());

            const auto append = [&](const std::span<const std::byte> bytes) {
                out.insert(out.end(), bytes.begin(), bytes.end());
            };

            const auto each = [&](const s00 begin, const s00 end) {
                for (const auto& stack : stacks) append(stack.subspan(begin, end - begin));
            };

            append(biases );
            append(weights);

            const std::array<std::byte, 4> zero {};

            for (u32 feature = 0; feature < InputDim; feature++)
            for (u32 bucket  = 0; bucket  < Stacks  ; bucket++ ) {
                append(psqt.subspan((s00 { feature } * Stacks + bucket) * 4, 4));
                append(zero);
            }

            each(L1Weights, L2Biases );
            each(L1Biases , L1Weights);

            // L2 reads the 16 activations of L1, including the skip neuron's; the padding columns read zeros.
            for (const auto& stack : stacks)
            for (u32 row = 0; row < L3; row++) append(stack.subspan(L2Weights + row * L2Padded, L2));

            each(L2Biases , L2Weights);
            each(L3Weights, StackEnd );
            each(L3Biases , L3Weights);

            return converted;
        }

    } // Stockfish15Format

    // Network:
    using StockfishNetwork = MantaRay::Network<Networks::Stockfish15>;

    constexpr std::string_view NetworkName = STOCKDORY_NETWORK_NAME;

    // Accumulator Stack:
    constexpr size_t AccumulatorStackSize = MaxDepth + 1;

    // Defaults to lazy updates
    using NetworkStack = MantaRay::AccumulatorStack<Networks::Stockfish15, AccumulatorStackSize>;

    using NetworkDelta = MantaRay::PieceDelta;

    inline StockfishNetwork Network;

    [[maybe_unused]]
    inline const bool NetworkLoaded = [] -> bool
    {
        const auto abort = [](const auto&... message) {
            std::cerr << "ERROR: Failed to load the embedded neural network: ";

            (std::cerr << ... << message) << std::endl;

            std::abort();
        };

        const Stockfish15Format::Converted converted =
            Stockfish15Format::Convert(std::as_bytes(std::span(_NeuralNetworkBinaryData)));

        if (!converted.Error.empty()) abort(converted.Error);

        const MantaRay::LoadResult result = Network.Load(converted.Bytes);

        if (!result) abort(result.Message(), " (tensor ", result.Tensor, ", index ", result.Index, ")");

        return true;
    }();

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
            return Board.PieceBoard(static_cast<PieceType>(piece), static_cast<Side>(side));
        }

        MantaRay::u08 SideToMove() const { return Board.SideToMove(); }

        MantaRay::u08 King(const MantaRay::u08 side) const
        {
            return ToSquare(Board.PieceBoard(PieceType::King, static_cast<Side>(side)));
        }

        MantaRay::u64 Occupied() const { return Board.Occupied(); }

        MantaRay::u08 At(const MantaRay::u08 sq) const
        {
            const Piece piece = Board[static_cast<Square>(sq)];

            return piece.Type() == NAPT ? 12 : piece.Side() * 6 + piece.Type();
        }

    };

    class AccumulatorDelta
    {

        NetworkDelta Internal {};

        friend class Evaluator;

        public:
        [[clang::always_inline]]
        void Remove    (const PieceType type, const Side side, const Square sq)
        {
            Internal.Remove(static_cast<MantaRay::Piece>(type), side, sq);
        }

        [[clang::always_inline]]
        void Insert    (const PieceType type, const Side side, const Square sq)
        {
            Internal.Insert(static_cast<MantaRay::Piece>(type), side, sq);
        }

        [[clang::always_inline]]
        void Transition(const PieceType type, const Side side, const Square from, const Square to)
        {
            Internal.Move(static_cast<MantaRay::Piece>(type), side, from, to);
        }

    };

    class Evaluator
    {

        mutable NetworkStack Internal { Network };

        public:
        Evaluator() {}

        // ReSharper disable once CppMemberFunctionMayBeConst
        void Reset(const Board& board) { Internal.Reset(NetworkBoardView { board }); }

        [[clang::always_inline]]
        // ReSharper disable once CppMemberFunctionMayBeConst
        void Push(const AccumulatorDelta& delta, const Board& after)
        {
            Internal.Push(delta.Internal, NetworkBoardView { after });
        }

        [[clang::always_inline]]
        // ReSharper disable once CppMemberFunctionMayBeConst
        void Pop() { Internal.Pop(); }

        [[clang::always_inline]]
        Score Evaluate(const Board& board) const
        {
            return Internal.Evaluate(NetworkBoardView { board }) * static_cast<Score>(NetworkOutputScale) / 1024;
        }

    };

} // StockDory

#endif //STOCKDORY_EVALUATION_H
