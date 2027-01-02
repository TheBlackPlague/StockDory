//
// Copyright (c) 2025-2026 Shaheryar Sohail and Lee Durbin
// SPDX-License-Identifier: AGPL-3.0-only
//

#ifndef STOCKDORY_TUNABLEPARAMETER_H
#define STOCKDORY_TUNABLEPARAMETER_H

#include <cstdint>

#ifdef BUILD_TUNING
#include <type_traits>
#include <vector>
#endif

namespace StockDory
{

#ifdef BUILD_TUNING

    struct TunableParameter
    {

        const char* Name;

        int32_t Default;
        int32_t     Min;
        int32_t     Max;

        void (*Set)(int32_t);

        static std::vector<TunableParameter>& All()
        {
            static std::vector<TunableParameter> parameters;

            return parameters;
        }

        template<typename T>
        static constexpr int32_t Encode(const T value)
        {
            if (std::is_floating_point_v<T>) {
                const double scaled = static_cast<double>(value) * 1000;

                return static_cast<int32_t>(scaled + (scaled < 0 ? -0.5 : 0.5));
            } else return static_cast<int32_t>(value);
        }

        template<auto& Variable>
        static bool Register(
            const char* name,
            const std::remove_reference_t<decltype(Variable)> value,
            const std::remove_reference_t<decltype(Variable)>  min ,
            const std::remove_reference_t<decltype(Variable)>  max )
        {
            using T = std::remove_reference_t<decltype(Variable)>;

            All().push_back({
                name,
                Encode(value),
                Encode( min ),
                Encode( max ),
                [](const int32_t _value)
                {
                    if (std::is_floating_point_v<T>) Variable = static_cast<T>(_value / 1000.0);
                    else                             Variable = static_cast<T>(_value         );
                }
            });

            return true;
        }

    };

#define PARAMETER(Type, Name, Value, Min, Max) \
    constinit Type Name = Value; \
    [[maybe_unused]] inline const bool Name##Registered = TunableParameter::Register<Name>(#Name, Value, Min, Max)

#else

#define PARAMETER(Type, Name, Value, Min, Max) constexpr Type Name = Value

#endif

    PARAMETER(uint8_t, TimeIncrementPartitionNumerator  ,  3,  1,  4);
    PARAMETER(uint8_t, TimeIncrementPartitionDenominator,  4,  4,  8);
    PARAMETER(uint8_t, TimeProcessingOverhead           , 10,  0, 50);
    PARAMETER(uint8_t, TimeHardLimitMultiplier          ,  5,  2,  8);
    PARAMETER(uint8_t, TimeHardLimitClockNumerator      ,  3,  1,  4);
    PARAMETER(uint8_t, TimeHardLimitClockDenominator    ,  4,  4,  8);

    PARAMETER(double, TimeSoftFractionMaximum, 41.600, 25.000, 60.000);
    PARAMETER(double, TimeSoftFractionDecay  , 34.400, 15.000, 50.000);
    PARAMETER(double, TimeSoftFractionRate   , 38.600, 15.000, 80.000);

    PARAMETER(uint8_t, TimeSingleMovePartitionNumerator  ,  1,  0,  2);
    PARAMETER(uint8_t, TimeSingleMovePartitionDenominator, 20, 10, 40);

    PARAMETER(uint8_t, TimeManagementMinimumDepth, 10    , 4    , 20    );
    PARAMETER(double , TimeNodeBase              ,  2.025, 1.500,  3.000);
    PARAMETER(double , TimeNodeEffortWeight      ,  1.350, 0.500,  1.500);

    PARAMETER(double , TimeBestMoveStabilityWeight ,  0.500, 0.000,  1.000);
    PARAMETER(uint8_t, TimeBestMoveStabilityMaximum, 10    , 4    , 20    );

    PARAMETER(uint8_t, TimeEvaluationTrendLookback,  4    , 1    ,  8    );
    PARAMETER(double , TimeEvaluationTrendWeight  ,  0.011, 0.002,  0.030);
    PARAMETER(double , TimeEvaluationTrendMinimum ,  0.576, 0.300,  1.000);
    PARAMETER(double , TimeEvaluationTrendMaximum ,  1.728, 1.000,  2.500);

    PARAMETER(uint16_t, AspirationWindowFallbackBound , 3500, 2000,  6000);
    PARAMETER(uint8_t , AspirationWindowMargin        ,   16,    8,    64);
    PARAMETER(uint16_t, AspirationWindowScoreDivisor  , 8192, 2048, 32768);
    PARAMETER(uint8_t , AspirationWindowWideningFactor,   48,   16,   128);
    PARAMETER(uint8_t , AspirationWindowMinimumDepth  ,    5,    3,     8);

    PARAMETER(uint8_t, CheckExtension, 1, 0, 1);

    PARAMETER(uint8_t , RFPMaximumDepth    ,   7,  3,   10);
    PARAMETER(uint8_t , RFPDepthFactor     ,  80, 40,  160);
    PARAMETER(uint8_t , RFPImprovingFactor ,  60,  0,  120);
    PARAMETER(uint16_t, RFPCorrectionFactor, 512,  0, 1024);

    PARAMETER(uint8_t, RazoringDepth           ,   1,  1,   3);
    PARAMETER(uint8_t, RazoringEvaluationMargin, 150, 75, 255);

    PARAMETER(uint8_t, NMPMinimumDepth              ,   3,  2,   8);
    PARAMETER(uint8_t, NMPMinimumReduction          ,   3,  1,   6);
    PARAMETER(uint8_t, NMPDepthFactor               ,   3,  2,   6);
    PARAMETER(uint8_t, NMPEvaluationFactor          , 180, 90, 255);
    PARAMETER(uint8_t, NMPMaximumEvaluationReduction,   3,  1,   6);

    PARAMETER(uint8_t, IIRMinimumDepth  , 4, 3, 8);
    PARAMETER(uint8_t, IIRDepthReduction, 1, 0, 2);

    PARAMETER(double, LMRTableBase   , -1.200, -2.000, 1.000);
    PARAMETER(double, LMRTableDivisor,  2.000,  1.500, 3.500);

    PARAMETER(uint8_t , LMRMinimumDepth       ,    3,   2,    8);
    PARAMETER(uint8_t , LMRMinimumMoves       ,    4,   2,    8);
    PARAMETER(uint16_t, LMRNotPVBonus         , 1024,   0, 2048);
    PARAMETER(uint16_t, LMRExpectedCutoffBonus, 2048,   0, 4096);
    PARAMETER(uint16_t, LMRTTAlphaBonus       ,  512,   0, 2048);
    PARAMETER(uint16_t, LMRNotImprovingBonus  , 1024,   0, 2048);
    PARAMETER(uint16_t, LMRGaveCheckPenalty   , 1024,   0, 2048);
    PARAMETER(uint16_t, LMRHistoryWeight      , 2048, 512, 8192);

    PARAMETER(uint8_t, FFPBase       , 150,  0, 255);
    PARAMETER(uint8_t, FFPDepthFactor, 150, 75, 255);

    PARAMETER(uint8_t, LMPMaximumDepth , 3, 1,  8);
    PARAMETER(uint8_t, LMPLastQuietBase, 3, 1, 16);

    PARAMETER(uint8_t, SEEPruningBase       , 100, 0, 255);
    PARAMETER(uint8_t, SEEPruningDepthFactor,  20, 0,  60);

    PARAMETER(uint8_t, SEMinimumDepth         ,  8, 4,  12);
    PARAMETER(uint8_t, SETTDepthMargin        ,  3, 1,   6);
    PARAMETER(uint8_t, SEDepthFactor          ,  1, 1,   4);
    PARAMETER(uint8_t, SEDoubleExtensionMargin, 24, 0, 100);
    PARAMETER(uint8_t, SEDoubleExtensionLimit , 10, 1,  16);

    PARAMETER(uint16_t, HistoryMultiplier  ,  300, 150,  450);
    PARAMETER(uint16_t, HistoryShiftDown   ,  250,   0,  500);
    PARAMETER(uint16_t, HistoryDecayFactorN,  750, 512, 1024);
    PARAMETER(uint16_t, HistoryDecayFactorD, 1024, 512, 8192);

    PARAMETER(int16_t, EvaluationHistoryAdjustmentMultiplier  ,   8,    1,   32);
    PARAMETER(int16_t, EvaluationHistoryAdjustmentOffset      ,   0, -128,  128);
    PARAMETER(int16_t, EvaluationHistoryAdjustmentMaximumBonus, 512,   64, 2048);
    PARAMETER(int16_t, EvaluationHistoryAdjustmentMaximumMalus, 256,   64, 2048);

    PARAMETER(uint16_t, CaptureHistoryMultiplier, 300, 150, 450);
    PARAMETER(uint16_t, CaptureHistoryShiftDown , 250,   0, 500);

    PARAMETER(uint8_t , CorrectionHistoryDepthDivisor      ,   8,  1,  32);
    PARAMETER(uint16_t, CorrectionHistoryMaximumBonus      , 256, 64, 512);
    PARAMETER(uint16_t, CorrectionHistoryMinorWeight       , 256, 64, 512);
    PARAMETER(uint16_t, CorrectionHistoryMajorWeight       , 256,  0, 512);
    PARAMETER(uint16_t, CorrectionHistoryContinuationWeight, 256,  0, 512);

    PARAMETER(uint16_t, MaterialScalingWeightPawn        ,    0,    0,   100);
    PARAMETER(uint16_t, MaterialScalingWeightKnight      ,  308,  150,   500);
    PARAMETER(uint16_t, MaterialScalingWeightBishop      ,  346,  150,   550);
    PARAMETER(uint16_t, MaterialScalingWeightRook        ,  521,  300,   800);
    PARAMETER(uint16_t, MaterialScalingWeightQueen       ,  994,  600,  1200);

    PARAMETER(uint8_t, TTReplacementDepthMargin, 3, 0, 6);

    PARAMETER(int16_t, QuiescenceSEEThreshold, 0, -200, 200);

    PARAMETER(uint16_t, SEEValuePawn  ,   82,  50,  150);
    PARAMETER(uint16_t, SEEValueKnight,  337, 200,  500);
    PARAMETER(uint16_t, SEEValueBishop,  365, 200,  500);
    PARAMETER(uint16_t, SEEValueRook  ,  477, 300,  700);
    PARAMETER(uint16_t, SEEValueQueen , 1025, 700, 1400);

    PARAMETER(int16_t , PolicyGoodCaptureSEEThreshold,     0, -200,   200);
    PARAMETER(uint8_t , PolicyGoodCaptureMultiplier  ,    20,    8,    40);
    PARAMETER(uint16_t, PolicyVictimValuePawn        ,  2000, 1000,  3000);
    PARAMETER(uint16_t, PolicyVictimValueKnight      ,  3000, 1500,  4500);
    PARAMETER(uint16_t, PolicyVictimValueBishop      ,  4000, 2000,  6000);
    PARAMETER(uint16_t, PolicyVictimValueRook        ,  5000, 2500,  7500);
    PARAMETER(uint16_t, PolicyVictimValueQueen       ,  6000, 3000,  9000);
    PARAMETER(uint16_t, PolicyKillerOneBonus         , 16384, 8192, 32768);
    PARAMETER(uint16_t, PolicyKillerTwoBonus         ,  8192, 4096, 16384);

#undef PARAMETER

}

#endif //STOCKDORY_TUNABLEPARAMETER_H
