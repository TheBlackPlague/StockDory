//
// Copyright (c) 2023-2026 Shaheryar Sohail and Lee Durbin
// SPDX-License-Identifier: AGPL-3.0-only
//

#ifndef STOCKDORY_EVALUATION_H
#define STOCKDORY_EVALUATION_H

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <span>
#include <string_view>
#include <vector>

#include <MantaRay/MantaRay.h>

#include "Model/NeuralNetworkBinary.h"

#include "Board.h"
#include "TunableParameter.h"

#ifndef STOCKDORY_NETWORK_NAME
#define STOCKDORY_NETWORK_NAME "Stockfish"
#endif

namespace StockDory
{

    // Architecture:
    //
    // Stockfish's network (SFNN with K32H3 + FullThreats + PP_3Wide inputs):
    //
    //   FT  : K32H3 (67584) + Threats (59808) + Pawn Pairs (4560) -> 1024 (x2 perspectives), i8 weights, i16 biases
    //   L1  : pairwise(clamp(x, 0, 255)) >> 9 -> 1024 -> 32 (sparse, 192 layer stacks)
    //   L2  : [sqr(L1) >> 21, clamp(L1 >> 7)] -> 64 -> 32
    //   L3  : [sqr(L1) >> 21, clamp(L1 >> 7), sqr(L2) >> 19, clamp(L2 >> 6)] -> 128 -> 1
    //   Out : (L3 + L1[30] - L1[31]) * 600 / 16384
    //
    // The quantisation factors below are chosen so that every scale is a power of two and
    // MantaRay's integer pipeline is bit-exact with Stockfish's:
    //
    //   accumulator 2^9, pairwise 2^9, L1 2^14, activations 2^7, L2 2^13, L3 2^14.
    namespace Networks
    {

        namespace SF
        {

            using namespace MantaRay;

            using Piece = MantaRay::Piece;

            // Stockfish's king buckets (K32H3): 32 buckets, horizontally mirrored such that the king
            // always lands on files e..h, indexed by the king square relative to the perspective.
            constexpr Array<u08, 64> KingBuckets = [] {
                Array<u08, 64> buckets {};

                for (u08 square = 0; square < 64; square++) {
                    const u08 rank = square / 8;
                    const u08 file = square % 8;

                    buckets[square] = static_cast<u08>(4 * (7 - rank) + (file < 4 ? file : 7 - file));
                }

                return buckets;
            }();

            constexpr u32 PieceSquares   = 11 * 64;
            constexpr u32 BlockSize      = 32 * PieceSquares;
            constexpr u32 Blocks         = 3;
            constexpr u32 PieceSquareDim = Blocks * BlockSize;

            // The key carries the king bucket, the mirror and the piece-square block of a perspective:
            //
            //   block 0: no rook or queen on the board,
            //   block 1: some rook or queen on the board, but the opponent has no queen,
            //   block 2: the opponent has a queen.
            //
            // The block changes on captures and promotions, not just king moves, so the trigger has no
            // KeyOf() and MantaRay re-derives the key from the board on every push.
            struct K32H3Trigger
            {

                constexpr static u32 KeyCount = Blocks * 64;

                template<typename Board>
                constexpr static u32 Key(const u08 perspective, const Board& board) noexcept
                {
                    const u08 king   = board.King(perspective);
                    const u32 bucket = KingBuckets[king ^ (56 * perspective)];
                    const u32 mirror = (king & 7) < 4;

                    const u64 heavy = board.Pieces(White, Piece::Rook ) | board.Pieces(Black, Piece::Rook ) |
                                      board.Pieces(White, Piece::Queen) | board.Pieces(Black, Piece::Queen);

                    const u32 block = board.Pieces(perspective ^ 1, Piece::Queen) ? 2 : heavy != 0;

                    return block * 64 + bucket * 2 + mirror;
                }

            };

            struct K32H3
            {

                using Trigger = K32H3Trigger;
                using Change  = PieceChange;

                constexpr static u32  InputSize  = PieceSquareDim;
                constexpr static u32  MaxActive  = 32;
                constexpr static u32  MaxChanges = 4;
                constexpr static bool Shared     = false;
                constexpr static bool Cached     = true;

                constexpr static u32 Index(const u08 perspective, const u32 key, const PieceChange& change) noexcept
                {
                    const u32 block  = key >> 6;
                    const u32 bucket = key >> 1 & 31;
                    const u32 flip   = 56 * perspective ^ (key & 1 ? 7 : 0);
                    const u32 type   = static_cast<u32>(change.Type);
                    const u32 plane  = change.Type == Piece::King ? 10 : 2 * type + (change.Side != perspective);

                    return block * BlockSize + bucket * PieceSquares + plane * 64 + (change.Square ^ flip);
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

            using Threats   = MantaRay::Threats<TI59808>;
            using PawnPairs = MantaRay::PawnPairs<PairMask::ThreeWide>;

            constexpr u32 ThreatDim = 59808;
            constexpr u32 PairDim   = 96 * 95 / 2;

            static_assert(Threats  ::InputSize == ThreatDim);
            static_assert(PawnPairs::InputSize == PairDim  );

            // Stockfish's layer stack selection (192 raw stacks):
            struct LayerStack
            {

                constexpr static u32 Count = 192;

                template<typename Board>
                constexpr static u32 Of(const Board& board) noexcept
                {
                    constexpr u64 QueenSide = 0x0F0F0F0F0F0F0F0F;

                    const u08 stm = board.SideToMove();

                    const u32 band   = (static_cast<u32>(std::popcount(board.Occupied())) - 1) / 4;
                    const u32 queens = 2 * (board.Pieces(stm    , Piece::Queen) != 0) +
                                           (board.Pieces(stm ^ 1, Piece::Queen) != 0);

                    const u64 pawns  = board.Pieces(White, Piece::Pawn) | board.Pieces(Black, Piece::Pawn);
                    const u32 layout = !pawns ? 2 : (pawns & QueenSide) && (pawns & ~QueenSide) ? 0 : 1;

                    const auto officers = [&](const u08 side) {
                        return std::popcount(
                            board.Pieces(side, Piece::Knight) | board.Pieces(side, Piece::Bishop) |
                            board.Pieces(side, Piece::Rook  ) | board.Pieces(side, Piece::Queen )
                        );
                    };

                    const u32 many = std::max(officers(White), officers(Black)) >= 2;

                    return ((band * 4 + queens) * 3 + layout) * 2 + many;
                }

            };

            constexpr u32 L1 = 1024;
            constexpr u32 L2 = 32;
            constexpr u32 L3 = 32;

            constexpr u32 Stacks = LayerStack::Count;

        } // SF

        constexpr auto Stockfish()
        {
            using namespace MantaRay;
            using namespace SF;

            using MantaRay::Clamp, MantaRay::ClippedReLU, MantaRay::Min, MantaRay::Square;

            auto [psqStm, psqNtm] = Input<K32H3    >();
            auto [thrStm, thrNtm] = Input<Threats  >();
            auto [ ppStm,  ppNtm] = Input<PawnPairs>();

            auto bias = Parameter(                L1, Biases <i16>(512));
            auto psq  = Linear   (PieceSquareDim, L1, Weights<i08>(512));
            auto thr  = Linear   (ThreatDim     , L1, Weights<i08>(512));
            auto pp   = Linear   (PairDim       , L1, Weights<i08>(512));

            auto l1 = Affine(L1             , Stacks * L2, Weights<i08>( 32).RowMajor(), Biases<i32>(16384));
            auto l2 = Affine(L2 * 2         , Stacks * L3, Weights<i08>( 64).RowMajor(), Biases<i32>( 8192));
            auto l3 = Affine(L2 * 2 + L3 * 2, Stacks     , Weights<i08>(128).RowMajor(), Biases<i32>(16384));

            auto ft = [&](const auto& psqIn, const auto& thrIn, const auto& ppIn) {
                return Pairwise(ClippedReLU(Wrap<i16>(psq(psqIn) + thr(thrIn) + pp(ppIn) + bias), 0, 255.0 / 512)) >> 9;
            };

            auto y1 = Select<LayerStack>(l1(Concat(ft(psqStm, thrStm, ppStm), ft(psqNtm, thrNtm, ppNtm))));

            auto h1 = Concat(
                Min(Square(Clamp(y1, -32768.0 / 16384, 32767.0 / 16384)) >> 21, 127.0 / 128),
                ClippedReLU(y1 >> 7, 0, 127.0 / 128)
            );

            auto y2 = Select<LayerStack>(l2(h1));

            auto h2 = Concat(
                Min(Square(Clamp(y2, -32768.0 / 8192, 32767.0 / 8192)) >> 19, 127.0 / 128),
                ClippedReLU(y2 >> 6, 0, 127.0 / 128)
            );

            auto y3 = Select<LayerStack>(l3(Concat(h1, h2)));

            auto skip = Slice(y1, L2 - 2, L2 - 1) - Slice(y1, L2 - 1, L2);

            return Output(
                y3 + skip,
                600,
                // The layout the loader below writes the Stockfish network out in:
                Exact(
                    bias,
                    psq.Weights(),
                    thr.Weights(),
                    pp .Weights(),
                    l1 .Weights(),
                    l1 .Biases (),
                    l2 .Weights(),
                    l2 .Biases (),
                    l3 .Weights(),
                    l3 .Biases ()
                )
            );
        }

    } // Networks

    // Stockfish Network Format:
    namespace StockfishFormat
    {

        using namespace MantaRay;
        using namespace Networks::SF;

        constexpr u32 Version         = 0x6A448AFA;
        constexpr u32 LayerTableHash  = 0x5A7AB1E5;
        constexpr u32 ThreatHash      = 0x2C41EAEA;
        constexpr u32 PairHash        = 0x5C80FA69;
        constexpr u32 PieceSquareHash = 0xAB005CEF;

        constexpr u32 TransformerHash = [] {
            u32 hash = 0;

            for (const u32 component : { ThreatHash, PairHash, PieceSquareHash }) hash = std::rotl(hash, 1) ^ component;

            return hash ^ L1 * 2;
        }();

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

        constexpr u32 NetworkHash = TransformerHash ^ ArchitectureHash ^ LayerTableHash;

        constexpr s00 StackBytes = 4 +
                                   L2 * 4 + L2 * L1           +
                                   L3 * 4 + L3 * L2 * 2       +
                                   1  * 4 + (L2 * 2 + L3 * 2) ;

        struct Reader
        {

            std::span<const std::byte> Bytes;
            s00                        Position = 0;
            bool                       Ok       = true;

            template<typename T>
            T Read() noexcept
            {
                T value {};

                if (Position + sizeof(T) > Bytes.size()) {
                    Ok = false;

                    return value;
                }

                for (s00 i = 0; i < sizeof(T); i++)
                    value |= static_cast<T>(static_cast<T>(std::to_integer<u08>(Bytes[Position + i])) << 8 * i);

                Position += sizeof(T);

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

        // MantaRay's threat and pawn pair rows mirror the board when the king is on files e..h, Stockfish's when
        // it is on files a..d. Both index the same features, so the live rows are a permutation of each other.
        inline std::vector<u32> ThreatRows()
        {
            using Change = Threats::Change;

            std::vector<u32> rows(ThreatDim, Threats::NoRow);

            for (u08 attacker = 0; attacker < 12; attacker++)
            for (u08 from     = 0; from     < 64; from++    ) {
                if (attacker % 6 == 0 && (from < 8 || from >= 56)) continue;

                for (u64 targets = Threats::Table.Pseudo[attacker][from]; targets; targets &= targets - 1) {
                    const u08 to = static_cast<u08>(std::countr_zero(targets));

                    for (u08 attacked = 0; attacked < 12; attacked++) {
                        const Change change { .Attacker = attacker, .From = from, .Attacked = attacked, .To = to };

                        const u32 row = Threats::Index(White, 0, change);

                        if (row == Threats::NoRow) continue;

                        // The same threat as Stockfish orients it. A semi-excluded pair (same piece type) keeps
                        // only one direction, and mirroring can flip which one, so fall back to the reverse threat,
                        // which is present exactly when this one is.
                        u32 source = Threats::Index(White, 1, change);

                        if (source == Threats::NoRow)
                            source = Threats::Index(
                                White, 1, { .Attacker = attacked, .From = to, .Attacked = attacker, .To = from }
                            );

                        if (source >= ThreatDim || (rows[row] != Threats::NoRow && rows[row] != source)) return {};

                        rows[row] = source;
                    }
                }
            }

            // Rows left unmapped are never active: they are the excluded direction of a semi-excluded pair.
            std::vector<bool> seen(ThreatDim);

            for (const u32 source : rows) {
                if (source == Threats::NoRow) continue;

                if (seen[source]) return {};

                seen[source] = true;
            }

            return rows;
        }

        inline std::vector<u32> PairRows()
        {
            const auto mirrored = [](const u32 id) { return id / 48 * 48 + (((id % 48 + 8) ^ 7) - 8); };
            const auto index    = [](const u32 a, const u32 b) {
                const u32 high = std::max(a, b);
                const u32 low  = std::min(a, b);

                return high * (high - 1) / 2 + low;
            };

            std::vector<u32> rows(PairDim);

            for (u32 first  = 1; first  < 96   ; first++ )
            for (u32 second = 0; second < first; second++)
                rows[index(first, second)] = index(mirrored(first), mirrored(second));

            return rows;
        }

        struct Converted
        {

            std::vector<std::byte> Bytes;
            std::string_view       Error;

        };

        // Converts a Stockfish network into the MantaRay file layout declared by Networks::Stockfish().
        inline Converted Convert(const std::span<const std::byte> file)
        {
            const auto fail = [](const std::string_view error) { return Converted { .Error = error }; };

            Reader reader { .Bytes = file };

            if (reader.Read<u32>() != Version    ) return fail("unsupported Stockfish network version");
            if (reader.Read<u32>() != NetworkHash) return fail("unsupported Stockfish network architecture");

            reader.Take(reader.Read<u32>());

            if (reader.Read<u32>() != LayerTableHash || reader.Read<u32>() != Stacks)
                return fail("unsupported Stockfish layer stack table");

            const u32 stored = reader.Read<u32>();

            if (stored == 0 || stored > Stacks) return fail("bad Stockfish layer stack count");

            std::array<u16, Stacks> fallback {};
            std::array<u16, Stacks> index    {};

            for (u16& f : fallback) if ((f = reader.Read<u16>()) >= Stacks) return fail("bad Stockfish layer stack");

            u32 count = 0;

            for (u32 s = 0; s < Stacks; s++) if (fallback[s] == s) index[s] = static_cast<u16>(count++);

            if (count != stored) return fail("bad Stockfish layer stack count");

            for (u32 s = 0; s < Stacks; s++) {
                if (fallback[fallback[s]] != fallback[s]) return fail("bad Stockfish layer stack fallback");

                index[s] = index[fallback[s]];
            }

            if (reader.Read<u32>() != TransformerHash) return fail("unsupported Stockfish feature transformer");

            const std::span<const std::byte> biases  = reader.Take(s00 { L1 } * 2             );
            const std::span<const std::byte> threats = reader.Take(s00 { L1 } * ThreatDim     );
            const std::span<const std::byte> pairs   = reader.Take(s00 { L1 } * PairDim       );
            const std::span<const std::byte> squares = reader.Take(s00 { L1 } * PieceSquareDim);

            std::vector<std::span<const std::byte>> stacks(stored);

            for (auto& stack : stacks) {
                if (reader.Read<u32>() != ArchitectureHash) return fail("unsupported Stockfish layer stack");

                stack = reader.Take(StackBytes - 4);
            }

            if (!reader.Ok || reader.Position != file.size()) return fail("bad Stockfish network size");

            const std::vector<u32> threatRows = ThreatRows();
            const std::vector<u32>   pairRows = PairRows  ();

            if (threatRows.empty()) return fail("bad threat feature mapping");

            Converted converted {};

            std::vector<std::byte>& out = converted.Bytes;

            out.reserve(file.size() + Stacks * StackBytes);

            const auto append = [&](const std::span<const std::byte> bytes) {
                out.insert(out.end(), bytes.begin(), bytes.end());
            };

            const auto row = [](const std::span<const std::byte> matrix, const u32 index) {
                return matrix.subspan(s00 { index } * L1, L1);
            };

            append(biases );
            append(squares);

            const std::array<std::byte, L1> unused {};

            for (const u32 source : threatRows) append(source == Threats::NoRow ? std::span<const std::byte>(unused) : row(threats, source));
            for (const u32 source :   pairRows) append(row(pairs  , source));

            // Per stack, Stockfish stores: L1 biases, L1 weights, L2 biases, L2 weights, L3 bias, L3 weights.
            constexpr s00 L1Biases  = 0;
            constexpr s00 L1Weights = L1Biases  + L2 * 4;
            constexpr s00 L2Biases  = L1Weights + L2 * L1;
            constexpr s00 L2Weights = L2Biases  + L3 * 4;
            constexpr s00 L3Biases  = L2Weights + L3 * L2 * 2;
            constexpr s00 L3Weights = L3Biases  + 4;
            constexpr s00 End       = L3Weights + L2 * 2 + L3 * 2;

            static_assert(End == StackBytes - 4);

            const auto each = [&](const s00 begin, const s00 end) {
                for (u32 s = 0; s < Stacks; s++) append(stacks[index[s]].subspan(begin, end - begin));
            };

            each(L1Weights, L2Biases );
            each(L1Biases , L1Weights);
            each(L2Weights, L3Biases );
            each(L2Biases , L2Weights);
            each(L3Weights, End      );
            each(L3Biases , L3Weights);

            return converted;
        }

    } // StockfishFormat

    // Network:
    using StockfishNetwork = MantaRay::Network<Networks::Stockfish>;

    constexpr std::string_view NetworkName = STOCKDORY_NETWORK_NAME;

    // Accumulator Stack:
    constexpr size_t AccumulatorStackSize = MaxDepth + 1;

    // Defaults to lazy updates
    using NetworkStack = MantaRay::AccumulatorStack<Networks::Stockfish, AccumulatorStackSize>;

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

        StockfishFormat::Converted converted = StockfishFormat::Convert(std::as_bytes(std::span(_NeuralNetworkBinaryData)));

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
