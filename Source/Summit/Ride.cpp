#include "Ride.h"
#include "Engine/Texture2D.h"
#include "Misc/FileHelper.h"
#if WITH_EDITOR
#include "UnrealClient.h"
#include "ShaderCompiler.h"
#endif
#include "ProceduralMeshComponent.h"
#include "Sound/SoundWaveProcedural.h"
#include "Camera/CameraComponent.h"
#include "Components/AudioComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/StaticMesh.h"
#include "Engine/Canvas.h"
#include "Engine/World.h"
#include "Engine/SkyLight.h"
#include "Components/SkyLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"
#include "HAL/IConsoleManager.h"
#if PLATFORM_ANDROID
#include "Android/AndroidApplication.h"
#include "Android/AndroidJNI.h"
#endif
IMPLEMENT_PRIMARY_GAME_MODULE(FDefaultGameModuleImpl, Summit, "Summit");

ASummitMode::ASummitMode()
{
    DefaultPawnClass=ASummitBike::StaticClass();
    HUDClass=ASummitHUD::StaticClass();
}

// World units are cm. The dynamics solver uses SI units and radians.
static double Bend(double X){return (2100*sin(X/7000)+850*sin(X/3400))*(1.-.96*FMath::SmoothStep(35000.,50000.,X)*(1.-FMath::SmoothStep(94000.,110000.,X)));}
static double Hill(double X){return (950*sin(X/13000)+90*sin(X/1700))*(1.-.97*FMath::SmoothStep(35000.,50000.,X)*(1.-FMath::SmoothStep(94000.,110000.,X)));}
static int Zone(double X){return (int(floor(X/50000))%5+5)%5;}

float URideDynamics::CalculateSlipRatio(float WheelSpeed, float VehicleSpeed, bool bIsRear)
{
    if (VehicleSpeed < 0.1f) return 0.0f;
    float Slip = (WheelSpeed - VehicleSpeed) / VehicleSpeed;
    return FMath::Clamp(Slip, -1.0f, 1.0f);
}

float URideDynamics::CalculateLateralForce(float SlipAngle, float Load, float Grip)
{
    const float PeakSlipAngle = 0.15f;
    const float PeakFactor = 1.0f;
    const float SlideFactor = 0.7f;
    float AbsSlip = FMath::Abs(SlipAngle);
    float Sign = SlipAngle >= 0 ? 1.0f : -1.0f;
    float Force;
    if (AbsSlip < PeakSlipAngle)
    {
        Force = PeakFactor * (AbsSlip / PeakSlipAngle) * Load * Grip * 9.81f;
    }
    else
    {
        Force = PeakFactor * Load * Grip * 9.81f * FMath::Lerp(1.0f, SlideFactor, FMath::Clamp((AbsSlip - PeakSlipAngle) / 0.3f, 0.0f, 1.0f));
    }
    return Force * Sign;
}

void URideDynamics::ApplyABS(float& BrakeForce, float SlipRatio, bool bIsFront)
{
    if (!bEnableABS) return;
    float AbsSlip = FMath::Abs(SlipRatio);
    if (AbsSlip > ABSThreshold)
    {
        float Modulation = 1.0f - FMath::Clamp((AbsSlip - ABSThreshold) / 0.3f, 0.0f, 1.0f);
        BrakeForce *= Modulation;
    }
}

bool URideDynamics::CheckCrash(float LeanAngle, float InSpeed)
{
    if (!bEnableCrashDetection) return false;
    float AbsLean = FMath::Abs(LeanAngle);
    if (AbsLean > CrashLeanThreshold && InSpeed > 5.0f) return true;
    if (InSpeed < LowSpeedBalanceThreshold && AbsLean > 0.8f) return true;
    return false;
}

void URideDynamics::ResetCrash()
{
    bIsCrashed = false;
    CrashTime = 0;
    Lean = 0;
    RollRate = 0;
}

void URideDynamics::Step(float D,float G,float B,float S,USummitProfile* P,FVector& X)
{
    if (bIsCrashed)
    {
        CrashTime += D;
        if (CrashTime > 3.0f) ResetCrash();
        Speed = FMath::Max(0.0f, Speed - D * 5.0f);
        X += FVector(cos(Heading), sin(Heading), 0) * Speed * 100 * D;
        X.Z = Hill(X.X) + 55 - 50 * (Front + Rear);
        return;
    }
    
    const bool Dirt = FMath::Abs(X.Y - Bend(X.X)) > 375;
    const float Radius = WheelRadius;
    const double Lane = (X.Y - Bend(X.X)) * .01;
    float Wet = FMath::SmoothStep(.74f, .96f, float(sin(X.X * .0020943951 + .28 * sin(Lane * 4)) * cos(Lane * 1.7)));
    
    float Grip;
    if (Dirt) Grip = DirtGrip;
    else Grip = DryGrip - WetGripReduction * Wet;
    
    // Get gear ratio from individual properties
    float GearRatio = 0.0f;
    switch (Gear)
    {
        case 1: GearRatio = GearRatio1; break;
        case 2: GearRatio = GearRatio2; break;
        case 3: GearRatio = GearRatio3; break;
        case 4: GearRatio = GearRatio4; break;
        case 5: GearRatio = GearRatio5; break;
        case 6: GearRatio = GearRatio6; break;
        default: GearRatio = GearRatio1; break;
    }
    float Ratio = GearRatio * FinalDriveRatio;
    RPM = FMath::Clamp(Speed * Ratio * 9.5493f / Radius, 1200.f, 11000.f);
    
    if (!P->Manual && RPM > 9100 && Gear < 6) ++Gear;
    else if (!P->Manual && RPM < 4300 && Gear > 1) --Gear;
    
    const float Grade = (Hill(X.X + 75) - Hill(X.X - 75)) / 150;
    
    float EngineTorque = 0.0f;
    if (RPM < 10800)
    {
        float NormRPM = (RPM - 1200) / (10800 - 1200);
        EngineTorque = P->TorqueNm * (0.3f + 0.7f * FMath::Sin(NormRPM * PI * 0.8f));
    }
    
    float Pull = G * EngineTorque * Ratio * 0.9f / (270 * Radius);
    
    float LoadTransfer = 270 * Accel * 0.58f / WheelBase;
    FrontLoad = FMath::Clamp(FrontWeightBias - LoadTransfer / (270 * 9.81f), 0.15f, 0.85f);
    RearLoad = 1.0f - FrontLoad;
    
    RearWheelSpeed = Speed;
    FrontWheelSpeed = Speed;
    
    float FrontBrakeForce = BrakeForceFront * B * BrakeBias;
    float RearBrakeForce = BrakeForceRear * B * (1.0f - BrakeBias);
    
    float LateralAccel = Speed * Turn;
    float MaxTotalAccel = Grip * 9.81f;
    float AvailableLongitudinal = FMath::Sqrt(FMath::Max(0.0f, MaxTotalAccel * MaxTotalAccel - LateralAccel * LateralAccel));
    
    float MaxFrontBrake = FrontLoad * AvailableLongitudinal;
    float MaxRearBrake = RearLoad * AvailableLongitudinal;
    
    FrontBrakeForce = FMath::Min(FrontBrakeForce, MaxFrontBrake);
    RearBrakeForce = FMath::Min(RearBrakeForce, MaxRearBrake);
    
    float RearSlipRatio = CalculateSlipRatio(RearWheelSpeed, Speed, true);
    float FrontSlipRatio = CalculateSlipRatio(FrontWheelSpeed, Speed, false);
    
    RearSlip = RearSlipRatio;
    FrontSlip = FrontSlipRatio;
    
    ApplyABS(FrontBrakeForce, FrontSlipRatio, true);
    ApplyABS(RearBrakeForce, RearSlipRatio, false);
    
    float Stop = FrontBrakeForce + RearBrakeForce;
    float Drag = 0.0018f * Speed * Speed;
    float RollingResistance = (Dirt ? 2.4f : 0.3f);
    float GradeForce = 9.81f * Grade;
    
    float DriveForce = FMath::Min(Pull * (1.0f - B), (1.0f - FrontLoad) * AvailableLongitudinal);
    float A = DriveForce - Stop - Drag - RollingResistance - GradeForce;
    
    float MaxSpeed = FMath::Max(1.0f, P->MaxKph / 3.6f);
    Speed = FMath::Clamp(Speed + A * D, 0.0f, MaxSpeed);
    
    Accel = FMath::FInterpTo(Accel, Speed > 0 ? A : 0.0f, D, 12);
    
    Spin = FMath::Fmod(Spin - Speed * D * 57.29578f / Radius, 360.0f);
    FrontWheelSpin = Spin;
    RearWheelSpin = Spin;
    
    auto Spring = [D, this](float& Z, float& V, float Force, bool bIsFront)
    {
        float DamperRate = (V > 0) ? DamperRateCompression : DamperRateRebound;
        V += D * (Force - SpringRate * Z - DamperRate * V) / 135.0f;
        Z = FMath::Clamp(Z + D * V, SuspensionTravelMin, SuspensionTravelMax);
        if (bIsFront) { FrontTravel = Z; FrontVelocity = V; }
        else { RearTravel = Z; RearVelocity = V; }
    };
    
    float Transfer = 270 * Accel * 0.58f / WheelBase;
    float Bump = Dirt ? 360 * sin(X.X * .04) : 0;
    Spring(Front, Vf, -Transfer + Bump, true);
    Spring(Rear, Vr, Transfer + (Dirt ? 360 * sin((X.X - 145) * .04) : 0), false);
    
    float BalanceTorqueVal = 0.0f;
    if (Speed < LowSpeedBalanceThreshold && Speed > 0.1f)
    {
        BalanceTorqueVal = -Lean * BalanceTorque * (1.0f - Speed / LowSpeedBalanceThreshold);
    }
    
    float TargetLean = S * FMath::Min(SteeringGain, atanf(Grip)) * FMath::Clamp(Speed / SteeringSpeedFactor, 0.0f, 1.0f);
    TargetLean = FMath::Clamp(TargetLean, -MaxLeanAngle, MaxLeanAngle);
    
    RollRate += D * (LeanRateGain * (TargetLean - Lean) - LeanRateDamping * RollRate) + D * BalanceTorqueVal;
    Lean += RollRate * D;
    Lean = FMath::Clamp(Lean, -MaxLeanAngle, MaxLeanAngle);
    
    if (CheckCrash(Lean, Speed))
    {
        bIsCrashed = true;
        CrashTime = 0;
    }
    
    float YawRate = 9.81f * tanf(Lean) / FMath::Max(4.0f, Speed) - CounterSteerGain * RollRate;
    YawRate += S * LowSpeedSteerGain * Speed * FMath::Clamp(1.0f - Speed / 7.0f, 0.0f, 1.0f);
    
    float Cap = Grip * 9.3f / FMath::Max(4.0f, Speed);
    Turn = FMath::Clamp(YawRate * FMath::Clamp(P->Handling, 0.5f, 1.6f), -Cap, Cap);
    
    Heading += D * Turn;
    X += FVector(cos(Heading), sin(Heading), 0) * Speed * 100 * D;
    
    double Offset = X.Y - Bend(X.X);
    if (FMath::Abs(Offset) > 420)
    {
        float Tangent = atanf((Bend(X.X + 50) - Bend(X.X - 50)) / 100);
        float Delta = FMath::UnwindRadians(Heading - Tangent);
        if (Offset * sin(Delta) > 0)
        {
            Speed *= FMath::Abs(cosf(Delta));
            Heading = Tangent + (cosf(Delta) < 0 ? PI : 0);
        }
        X.Y = Bend(X.X) + FMath::Clamp(Offset, -420., 420.);
    }
    
    X.Z = Hill(X.X) + 55 - 50 * (Front + Rear);
    P->Km += Speed * D * .001f;
}

ASummitBike::ASummitBike()
{
    PrimaryActorTick.bCanEverTick=true;
    SetRootComponent(CreateDefaultSubobject<USceneComponent>("Frame"));
    Drive=CreateDefaultSubobject<URideDynamics>("Dynamics");
    View=CreateDefaultSubobject<UCameraComponent>("Camera");
    Motor=CreateDefaultSubobject<UAudioComponent>("Exhaust");
    Lamp=CreateDefaultSubobject<USpotLightComponent>("Headlight");
    View->SetupAttachment(RootComponent);
    Motor->SetupAttachment(RootComponent);
    Lamp->SetupAttachment(RootComponent);
    Lamp->SetRelativeLocation(FVector(85,0,40));
    Lamp->SetCastShadows(false); Lamp->SetLightColor(FLinearColor(1,.72f,.42f));Lamp->SetRelativeRotation(FRotator(-6,0,0));
    
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cone(TEXT("/Engine/BasicShapes/Cone.Cone"));
    
    // Helper to create parts with collision enabled for physics
    auto Part=[&](FName Name,FVector At,FVector Scale,bool bTire,UStaticMesh* Mesh=nullptr,bool bEnableCollision=false){
        auto* M=CreateDefaultSubobject<UStaticMeshComponent>(Name);
        M->SetupAttachment(RootComponent);
        UStaticMesh* UseMesh = Mesh ? Mesh : (bTire ? Cylinder.Object.Get() : Cube.Object.Get());
        M->SetStaticMesh(UseMesh);
        M->SetRelativeTransform(FTransform(FRotator(0,0,bTire?90:0),At,Scale));
        M->SetCollisionEnabled(bEnableCollision?ECollisionEnabled::QueryAndPhysics:ECollisionEnabled::NoCollision);
        M->SetCollisionObjectType(ECC_WorldDynamic);
        M->SetCollisionResponseToAllChannels(ECR_Block);
        M->SetCollisionResponseToChannel(ECC_Pawn,ECR_Ignore);
        M->SetCollisionResponseToChannel(ECC_Camera,ECR_Ignore);
        return M;
    };
    
    // === WHEELS (19" front, 18" rear - classic Enfield sizes) ===
    Part("FrontWheel", {72,0,-21}, {0.68, 0.68, 0.14}, true, nullptr, true);
    Part("FrontTire", {72,0,-21}, {0.72, 0.72, 0.18}, true, Cylinder.Object, true);
    Part("RearWheel", {-72,0,-21}, {0.65, 0.65, 0.19}, true, nullptr, true);
    Part("RearTire", {-72,0,-21}, {0.70, 0.70, 0.22}, true, Cylinder.Object, true);
    Part("FrontDisc", {72.5, 8, -21}, {0.22, 0.22, 0.02}, false, Cylinder.Object);
    Part("RearDisc", {-72.5, 8, -21}, {0.20, 0.20, 0.02}, false, Cylinder.Object);
    
    // === FUEL TANK - Iconic teardrop shape ===
    Part("Tank", {0,0,11}, {1.35, 0.45, 0.52}, false);
    Part("TankIndentL", {-5, -12, 11}, {0.3, 0.15, 0.4}, false, Sphere.Object);
    Part("TankIndentR", {-5, 12, 11}, {0.3, 0.15, 0.4}, false, Sphere.Object);
    Part("FuelCap", {15, 0, 18}, {0.12, 0.12, 0.06}, false, Sphere.Object);
    Part("TankBadge", {10, 0, 16}, {0.25, 0.15, 0.05}, false);
    
    // === HANDLEBARS ===
    Part("Handlebar", {55, 0, 53}, {0.09, 0.85, 0.09}, false);
    Part("HandlebarRiserL", {55, -18, 50}, {0.06, 0.06, 0.15}, false, Cylinder.Object);
    Part("HandlebarRiserR", {55, 18, 50}, {0.06, 0.06, 0.15}, false, Cylinder.Object);
    Part("BarEndL", {55, -42, 53}, {0.04, 0.04, 0.04}, false, Sphere.Object);
    Part("BarEndR", {55, 42, 53}, {0.04, 0.04, 0.04}, false, Sphere.Object);
    
    // === FRONT FORK ===
    for(int Side:{-1,1}){
        FName ForkName = Side>0 ? "ForkSliderR" : "ForkSliderL";
        Part(ForkName, {63.0, Side*10.5, 15.0}, {0.055, 0.055, 0.78}, false)->SetRelativeRotation(FRotator(14,0,0));
        FName LowerName = Side>0 ? "ForkLowerR" : "ForkLowerL";
        Part(LowerName, {70.0, Side*11.0, -5.0}, {0.07, 0.07, 0.15}, false, Cylinder.Object)->SetRelativeRotation(FRotator(14,0,0));
        FName GaiterName = Side>0 ? "ForkGaiterR" : "ForkGaiterL";
        Part(GaiterName, {63.0, Side*10.5, 5.0}, {0.07, 0.07, 0.25}, false, Cylinder.Object)->SetRelativeRotation(FRotator(14,0,0));
    }
    Part("TripleTreeTop", {58.0, 0.0, 56.0}, {0.35, 0.45, 0.05}, false);
    Part("TripleTreeBottom", {58.0, 0.0, 38.0}, {0.35, 0.4, 0.05}, false);
    Part("StemNut", {58.0, 0.0, 59.0}, {0.06, 0.06, 0.04}, false, Sphere.Object);
    Part("FrontFender", {72.0, 0.0, 2.0}, {0.75, 0.25, 0.15}, false);
    
    // === REAR SWINGARM ===
    Part("SwingarmL", {-20.0, -8.0, -8.0}, {0.08, 0.08, 1.2}, false)->SetRelativeRotation(FRotator(0, -5, 0));
    Part("SwingarmR", {-20.0, 8.0, -8.0}, {0.08, 0.08, 1.2}, false)->SetRelativeRotation(FRotator(0, 5, 0));
    Part("SwingarmPivot", {-20.0, 0.0, -8.0}, {0.12, 0.2, 0.12}, false, Cylinder.Object)->SetRelativeRotation(FRotator(90,0,0));
    Part("ChainAdjusterL", {-68.0, -12.0, -12.0}, {0.06, 0.04, 0.06}, false);
    Part("ChainAdjusterR", {-68.0, 12.0, -12.0}, {0.06, 0.04, 0.06}, false);
    
    // === REAR SHOCKS (Twin shocks - classic Enfield) ===
    for(int Side:{-1,1}){
        FName ShockName = Side>0 ? "RearShockR" : "RearShockL";
        Part(ShockName, {-35.0, Side*14.0, 10.0}, {0.05, 0.05, 0.45}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-25, 0, Side*10));
    }
    
    // === ENGINE - Air-cooled single cylinder ===
    Part("EngineCase", {1, 0, -6}, {0.42, 0.38, 0.4}, false);
    Part("Cylinder", {5, 0, 2}, {0.18, 0.18, 0.35}, false, Cylinder.Object);
    Part("CylinderHead", {5, 0, 6}, {0.22, 0.22, 0.12}, false, Cylinder.Object);
    for(int i=0; i<6; i++){
        Part(FName(*FString::Printf(TEXT("Fin%d"),i)), {5, 0, 2 + i*0.05}, {0.25, 0.02, 0.04}, false)->SetRelativeRotation(FRotator(0, i*30, 0));
    }
    Part("PushrodTube1", {3, -3, 0}, {0.02, 0.02, 0.25}, false, Cylinder.Object);
    Part("PushrodTube2", {3, 3, 0}, {0.02, 0.02, 0.25}, false, Cylinder.Object);
    Part("Gearbox", {-3, 0, -8}, {0.25, 0.22, 0.25}, false);
    Part("OilCooler", {-8, -12, 0}, {0.15, 0.08, 0.2}, false);
    
    // === EXHAUST SYSTEM ===
    Part("ExhaustHeader", {5, 10, 2}, {0.06, 0.06, 0.4}, false, Cylinder.Object)->SetRelativeRotation(FRotator(0, 90, -20));
    Part("Muffler", {-61, 23, -17}, {0.15, 0.15, 1.0}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-14, 0, 0));
    Part("MufflerTip", {-61, 23, -30}, {0.18, 0.18, 0.08}, false, Cone.Object)->SetRelativeRotation(FRotator(-14, 180, 0));
    Part("HeatShield", {5, 12, 1}, {0.1, 0.02, 0.3}, false);
    
    // === FRAME - Single cradle ===
    Part("FrameTopTube", {30, 0, 35}, {0.07, 0.07, 0.6}, false, Cylinder.Object)->SetRelativeRotation(FRotator(0, 90, 0));
    Part("FrameDownTube", {40, 0, 20}, {0.07, 0.07, 0.5}, false, Cylinder.Object)->SetRelativeRotation(FRotator(20, 90, 0));
    Part("FrameSeatTube", {-20, 0, 28}, {0.07, 0.07, 0.35}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-10, 90, 0));
    Part("FrameRearLoopL", {-30, -12, 30}, {0.06, 0.06, 0.3}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-15, 90, -20));
    Part("FrameRearLoopR", {-30, 12, 30}, {0.06, 0.06, 0.3}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-15, 90, 20));
    Part("EngineMountFront", {5, 0, -10}, {0.15, 0.3, 0.05}, false);
    Part("EngineMountRear", {-5, 0, -10}, {0.15, 0.3, 0.05}, false);
    
    // === SEAT ===
    Part("Seat", {-46, 0, 29}, {0.75, 0.35, 0.12}, false);
    Part("SeatCowl", {-60, 0, 30}, {0.4, 0.25, 0.15}, false);
    
    // === REAR FENDER / TAIL ===
    Part("RearFender", {-60, 0, 20}, {0.5, 0.3, 0.1}, false);
    Part("TailLight", {-80, 0, 28}, {0.12, 0.1, 0.06}, false);
    Part("LicensePlate", {-82, 0, 20}, {0.15, 0.1, 0.02}, false)->SetRelativeRotation(FRotator(-20,0,0));
    
    // === INSTRUMENT CLUSTER - Analog/Digital ===
    Part("Speedo", {58, -9, 52}, {0.18, 0.18, 0.1}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-10,0,0));
    Part("Tachometer", {58, 9, 52}, {0.18, 0.18, 0.1}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-10,0,0));
    Part("DigitalDisplay", {58, 0, 50}, {0.15, 0.08, 0.04}, false);
    Part("IndicatorNeutral", {55, -15, 54}, {0.03, 0.03, 0.02}, false, Sphere.Object);
    Part("IndicatorHighBeam", {55, 15, 54}, {0.03, 0.03, 0.02}, false, Sphere.Object);
    Part("IndicatorTurnL", {52, -15, 54}, {0.03, 0.03, 0.02}, false, Sphere.Object);
    Part("IndicatorTurnR", {52, 15, 54}, {0.03, 0.03, 0.02}, false, Sphere.Object);
    
    // === MIRRORS - Round chrome mirrors on stalks ===
    for(int Side:{-1,1}){
        FName MirrorName = Side>0 ? "MirrorR" : "MirrorL";
        FName StalkName = Side>0 ? "MirrorStalkR" : "MirrorStalkL";
        Part(StalkName, {55.0, Side*20.0, 53.0}, {0.03, 0.03, 0.12}, false, Cylinder.Object);
        Part(MirrorName, {55.0, Side*28.0, 55.0}, {0.12, 0.12, 0.04}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-15, Side*30, 0));
        Part(FName(*FString::Printf(TEXT("%sGlass"), *MirrorName.ToString())), {55.0, Side*28.0, 55.0}, {0.11, 0.11, 0.03}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-15, Side*30, 0));
    }
    
    // === HEADLIGHT ASSEMBLY - Round 7" classic ===
    Part("HeadlightHousing", {85.0, 0.0, 40.0}, {0.25, 0.25, 0.15}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-6,0,0));
    Part("HeadlightRim", {85.0, 0.0, 40.0}, {0.27, 0.27, 0.03}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-6,0,0));
    Part("HeadlightGlass", {85.0, 0.0, 40.0}, {0.22, 0.22, 0.02}, false, Cylinder.Object)->SetRelativeRotation(FRotator(-6,0,0));
    Part("HeadlightReflector", {85.0, 0.0, 40.1}, {0.2, 0.2, 0.08}, false, Cone.Object)->SetRelativeRotation(FRotator(174,0,0));
    
    // === FOOT PEGS & CONTROLS ===
    for(int Side:{-1,1}){
        FName PegName = Side>0 ? "FootPegR" : "FootPegL";
        Part(PegName, {1.0, Side*24.0, -14.0}, {0.05, 0.15, 0.05}, false, Cylinder.Object)->SetRelativeRotation(FRotator(90,0,0));
        if(Side > 0) Part("BrakePedal", {5.0, 18.0, -12.0}, {0.04, 0.08, 0.2}, false)->SetRelativeRotation(FRotator(-10,0,0));
        else Part("ShiftPedal", {-5.0, -18.0, -12.0}, {0.04, 0.08, 0.15}, false)->SetRelativeRotation(FRotator(-10,0,0));
    }
    
    // === CUSTOM BIKE MESH (for GLB import) ===
    Custom=CreateDefaultSubobject<UProceduralMeshComponent>("CustomBike");
    Custom->SetupAttachment(RootComponent);
    Custom->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Custom->SetMaterial(0,Cube.Object->GetMaterial(0));
    
    // === RIDER PLACEHOLDER PARTS ===
    Part("Hip", {-22,0,43}, {0.41,0.56,0.28}, false);
    Part("Yoke", {-21,0,79}, {0.4,0.475,0.145}, false);
    Part("Helmet", {-2,0,112}, {0.34,0.32,0.36}, false);
    Part("Visor", {12,0,114}, {0.31,0.347,0.16}, false);
    Part("Coat", {-17,0,69}, {0.39,0.44,0.61}, false);
    for(int Sign:{-1,1}){
        Part(Sign>0?"LeftLeg":"RightLeg", {-12,Sign*24.,16}, {0.31,0.14,0.58}, false);
        Part(Sign>0?"LeftArm":"RightArm", {21,Sign*26.,71}, {0.83,0.175,0.18}, false);
    }
    
    // Apply sphere mesh to rider parts and chrome parts for rounded look
    TArray<UStaticMeshComponent*> Pieces;
    GetComponents(Pieces);
    for(auto* Piece:Pieces){
        const FString N=Piece->GetName();
        if(N==TEXT("Hip")||N==TEXT("Yoke")||N==TEXT("Helmet")||N==TEXT("Visor")||N==TEXT("Coat")||
           N.EndsWith(TEXT("Arm"))||N.EndsWith(TEXT("Leg"))||N.Contains(TEXT("Mirror"))||
           N.Contains(TEXT("Headlight"))||N.Contains(TEXT("FuelCap"))||N.Contains(TEXT("StemNut"))||
           N.Contains(TEXT("BarEnd"))||N.Contains(TEXT("Indicator")))
        {
            Piece->SetStaticMesh(Sphere.Object);
        }
        if(N.EndsWith(TEXT("Arm"))||N==TEXT("Coat")) Piece->SetRelativeRotation(FRotator(-21,0,0));
        if(N.Contains(TEXT("Mirror")) && N.Contains(TEXT("Glass"))) Piece->SetRelativeRotation(FRotator(-15, Piece->GetRelativeRotation().Yaw, 0));
    }
}

static void Paint(UStaticMeshComponent* M,FLinearColor C)
{
    M->SetVectorParameterValueOnMaterials(TEXT("Color"),FVector(C.R,C.G,C.B));
}

// Helper to draw circle using line segments (member of ASummitHUD)
void ASummitHUD::DrawCircleHUD(float X, float Y, float Radius, int32 NumSides, const FLinearColor& Color)
{
    if (Radius <= 0) return;
    const float AngleStep = 2.f * PI / NumSides;
    float PrevX = X + Radius;
    float PrevY = Y;
    for (int32 i = 1; i <= NumSides; ++i)
    {
        float Angle = i * (2.f * PI / NumSides);
        float CurrX = X + Radius * cosf(Angle);
        float CurrY = Y + Radius * sinf(Angle);
        DrawLine(PrevX, PrevY, CurrX, CurrY, Color);
        PrevX = CurrX;
        PrevY = CurrY;
    }
}

void ASummitHUD::DrawCockpitCluster(ASummitBike* Bike, float W, float H, float K)
{
    float ClusterX = W * 0.5f;
    float ClusterY = H * 0.85f;
    float ClusterScale = FMath::Min(W, H) * 0.0006f;
    
    float SpeedoCX = ClusterX - 180 * ClusterScale;
    float SpeedoCY = ClusterY;
    float SpeedoR = 100 * ClusterScale;
    
    DrawCircleHUD(SpeedoCX, SpeedoCY, SpeedoR, 32, FLinearColor(0.03f, 0.03f, 0.04f, 0.9f));
    DrawCircleHUD(SpeedoCX, SpeedoCY, SpeedoR * 0.95f, 32, FLinearColor(0.08f, 0.08f, 0.1f, 0.9f));
    
    for(int i=0; i<=16; i++){
        float Angle = FMath::DegreesToRadians(150.0f + i * 15.0f);
        float InnerR = SpeedoR * 0.75f;
        float OuterR = SpeedoR * 0.9f;
        float Major = (i % 2 == 0) ? OuterR : OuterR * 0.9f;
        FLinearColor TickColor = (i % 2 == 0) ? FLinearColor(0.9f, 0.85f, 0.6f) : FLinearColor(0.6f, 0.55f, 0.4f);
        DrawLine(SpeedoCX + cosf(Angle) * InnerR, SpeedoCY + sinf(Angle) * InnerR,
                 SpeedoCX + cosf(Angle) * Major, SpeedoCY + sinf(Angle) * Major, TickColor, 2 * ClusterScale);
        if(i % 2 == 0){
            float NumAngle = Angle - 0.1f;
            float NumR = OuterR * 1.15f;
            FString SpeedText = FString::Printf(TEXT("%d"), i * 10);
            float TW, TH;
            GetTextSize(SpeedText, TW, TH, nullptr, K * 0.7f);
            DrawText(SpeedText, FLinearColor(0.9f, 0.85f, 0.6f),
                     SpeedoCX + cosf(NumAngle) * NumR - TW * 0.5f,
                     SpeedoCY + sinf(NumAngle) * NumR - TH * 0.5f, nullptr, K * 0.7f);
        }
    }
    
    float SpeedKph = Bike->Drive->Speed * 3.6f;
    float NeedleAngle = FMath::DegreesToRadians(150.0f + FMath::Clamp(SpeedKph / 160.0f, 0.0f, 1.0f) * 240.0f);
    float NeedleLen = SpeedoR * 0.85f;
    DrawLine(SpeedoCX, SpeedoCY,
             SpeedoCX + cosf(NeedleAngle) * NeedleLen,
             SpeedoCY + sinf(NeedleAngle) * NeedleLen,
             FLinearColor(1.0f, 0.02f, 0.005f), 3 * ClusterScale);
    DrawCircleHUD(SpeedoCX, SpeedoCY, 6 * ClusterScale, 16, FLinearColor(1.0f, 0.02f, 0.005f));
    
    FString DigitalSpeed = FString::Printf(TEXT("%03.0f"), SpeedKph);
    float DTW, DTH;
    GetTextSize(DigitalSpeed, DTW, DTH, nullptr, K * 1.2f);
    DrawText(DigitalSpeed, FLinearColor(0.56f, 1.0f, 0.87f),
             SpeedoCX - DTW * 0.5f, SpeedoCY - DTH * 0.5f + 10 * ClusterScale, nullptr, K * 1.2f);
    FString KmphText = TEXT("km/h");
    GetTextSize(KmphText, DTW, DTH, nullptr, K * 0.5f);
    DrawText(KmphText, FLinearColor(0.6f, 0.55f, 0.45f),
             SpeedoCX - DTW * 0.5f, SpeedoCY + DTH * 1.5f + 10 * ClusterScale, nullptr, K * 0.5f);
    
    FString OdoText = FString::Printf(TEXT("ODO %.1f km"), Bike->Profile->Km);
    GetTextSize(OdoText, DTW, DTH, nullptr, K * 0.45f);
    DrawText(OdoText, FLinearColor(0.5f, 0.5f, 0.55f),
             SpeedoCX - DTW * 0.5f, SpeedoCY + SpeedoR * 1.3f, nullptr, K * 0.45f);
    
    // Tachometer (right)
    float TachoCX = ClusterX + 180 * ClusterScale;
    float TachoCY = ClusterY;
    float TachoR = 100 * ClusterScale;
    
    DrawCircleHUD(TachoCX, TachoCY, TachoR, 32, FLinearColor(0.03f, 0.03f, 0.04f, 0.9f));
    DrawCircleHUD(TachoCX, TachoCY, TachoR * 0.95f, 32, FLinearColor(0.08f, 0.08f, 0.1f, 0.9f));
    
    for(int i=0; i<=11; i++){
        float Angle = FMath::DegreesToRadians(150.0f + i * 21.8f);
        float InnerR = TachoR * 0.75f;
        float OuterR = TachoR * 0.9f;
        FLinearColor TickColor = FLinearColor(0.9f, 0.85f, 0.6f);
        DrawLine(TachoCX + cosf(Angle) * InnerR, TachoCY + sinf(Angle) * InnerR,
                 TachoCX + cosf(Angle) * OuterR, TachoCY + sinf(Angle) * OuterR, TickColor, 2 * ClusterScale);
        if(i % 2 == 0){
            float NumAngle = Angle - 0.1f;
            float NumR = OuterR * 1.15f;
            FString RpmText = FString::Printf(TEXT("%d"), i * 1000);
            float TW, TH;
            GetTextSize(RpmText, TW, TH, nullptr, K * 0.55f);
            DrawText(RpmText, FLinearColor(0.7f, 0.65f, 0.5f),
                     TachoCX + cosf(NumAngle) * NumR - TW * 0.5f,
                     TachoCY + sinf(NumAngle) * NumR - TH * 0.5f, nullptr, K * 0.55f);
        }
    }
    
    for(int i=9; i<=11; i++){
        float Angle = FMath::DegreesToRadians(150.0f + i * 21.8f);
        float InnerR = TachoR * 0.75f;
        float OuterR = TachoR * 0.9f;
        DrawLine(TachoCX + cosf(Angle) * InnerR, TachoCY + sinf(Angle) * InnerR,
                 TachoCX + cosf(Angle) * OuterR, TachoCY + sinf(Angle) * OuterR,
                 FLinearColor(1.0f, 0.2f, 0.1f), 3 * ClusterScale);
    }
    
    float RpmNorm = FMath::Clamp(Bike->Drive->RPM / 11000.0f, 0.0f, 1.0f);
    float TachoNeedleAngle = FMath::DegreesToRadians(150.0f + RpmNorm * 240.0f);
    float TachoNeedleLen = TachoR * 0.85f;
    DrawLine(TachoCX, TachoCY,
             TachoCX + cosf(TachoNeedleAngle) * TachoNeedleLen,
             TachoCY + sinf(TachoNeedleAngle) * TachoNeedleLen,
             FLinearColor(1.0f, 0.02f, 0.005f), 3 * ClusterScale);
    DrawCircleHUD(TachoCX, TachoCY, 6 * ClusterScale, 16, FLinearColor(1.0f, 0.02f, 0.005f));
    
    FString DigitalRpm = FString::Printf(TEXT("%04.0f RPM"), Bike->Drive->RPM);
    GetTextSize(DigitalRpm, DTW, DTH, nullptr, K * 0.7f);
    DrawText(DigitalRpm, FLinearColor(0.56f, 1.0f, 0.87f),
             TachoCX - DTW * 0.5f, TachoCY - DTH * 0.5f + 10 * ClusterScale, nullptr, K * 0.7f);
    
    // Gear indicator
    FString GearText = Bike->Profile->Manual ? FString::Printf(TEXT("M%d"), Bike->Drive->Gear) : FString::Printf(TEXT("A%d"), Bike->Drive->Gear);
    GetTextSize(GearText, DTW, DTH, nullptr, K * 1.5f);
    DrawText(GearText, FLinearColor(1.0f, 0.6f, 0.1f),
             ClusterX - DTW * 0.5f, ClusterY - DTH * 0.5f, nullptr, K * 1.5f);
    
    // Indicator lights
    float IndY = ClusterY - SpeedoR * 1.4f;
    FLinearColor NCol = (Bike->Drive->Gear == 0) ? FLinearColor(0.2f, 1.0f, 0.3f) : FLinearColor(0.1f, 0.3f, 0.15f);
    DrawCircleHUD(ClusterX - 60 * ClusterScale, IndY, 8 * ClusterScale, 12, NCol);
    FLinearColor HBCol = Bike->High ? FLinearColor(0.2f, 0.5f, 1.0f) : FLinearColor(0.1f, 0.2f, 0.4f);
    DrawCircleHUD(ClusterX + 60 * ClusterScale, IndY, 8 * ClusterScale, 12, HBCol);
    FLinearColor TCol = FLinearColor(1.0f, 0.55f, 0.1f);
    DrawCircleHUD(ClusterX - 120 * ClusterScale, IndY, 8 * ClusterScale, 12, TCol * 0.3f);
    DrawCircleHUD(ClusterX + 120 * ClusterScale, IndY, 8 * ClusterScale, 12, TCol * 0.3f);
}

void ASummitBike::SetupNightPostProcess()
{
    // === CINEMATIC NIGHT POST-PROCESS ===
    View->PostProcessSettings.bOverride_BloomIntensity=true;
    View->PostProcessSettings.BloomIntensity=0.4f;
    View->PostProcessSettings.bOverride_BloomThreshold=true;
    View->PostProcessSettings.BloomThreshold=0.8f;
    View->PostProcessSettings.bOverride_BloomSizeScale=true;
    View->PostProcessSettings.BloomSizeScale=1.2f;
    
    View->PostProcessSettings.bOverride_AutoExposureMethod=true;
    View->PostProcessSettings.AutoExposureMethod=AEM_Manual;
    View->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure=true;
    View->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure=false;
    View->PostProcessSettings.bOverride_AutoExposureBias=true;
    View->PostProcessSettings.AutoExposureBias=-1.0f;
    View->PostProcessSettings.bOverride_AutoExposureMinBrightness=true;
    View->PostProcessSettings.bOverride_AutoExposureMaxBrightness=true;
    View->PostProcessSettings.AutoExposureMinBrightness=0.01f;
    View->PostProcessSettings.AutoExposureMaxBrightness=16.0f;
    View->PostProcessSettings.bOverride_AutoExposureSpeedUp=true;
    View->PostProcessSettings.AutoExposureSpeedUp=2.0f;
    View->PostProcessSettings.bOverride_AutoExposureSpeedDown=true;
    View->PostProcessSettings.AutoExposureSpeedDown=1.0f;
    
    // Color grading for warm/cool night contrast
    View->PostProcessSettings.bOverride_ColorSaturation=true;
    View->PostProcessSettings.ColorSaturation=FVector4(0.9f, 0.9f, 1.1f, 1.0f);
    View->PostProcessSettings.bOverride_ColorContrast=true;
    View->PostProcessSettings.ColorContrast=FVector4(1.1f, 1.1f, 1.1f, 1.0f);
    View->PostProcessSettings.bOverride_ColorGain=true;
    View->PostProcessSettings.ColorGain=FVector4(1.0f, 0.95f, 0.9f, 1.0f);
    View->PostProcessSettings.bOverride_ColorOffset=true;
    View->PostProcessSettings.ColorOffset=FVector4(0.0f, 0.0f, 0.01f, 0.0f);
    
    // Filmic tonemapper (use ColorGain/ColorOffset instead of deprecated film settings)
    View->PostProcessSettings.bOverride_ColorGain=true;
    View->PostProcessSettings.ColorGain=FVector4(1.0f, 0.95f, 0.9f, 1.0f);
    View->PostProcessSettings.bOverride_ColorOffset=true;
    View->PostProcessSettings.ColorOffset=FVector4(0.0f, 0.0f, 0.01f, 0.0f);
    
    // Vignette for cinematic feel
    View->PostProcessSettings.bOverride_VignetteIntensity=true;
    View->PostProcessSettings.VignetteIntensity=0.3f;
    
    // Lens effects (subtle)
    View->PostProcessSettings.bOverride_LensFlareIntensity=true;
    View->PostProcessSettings.LensFlareIntensity=0.15f;
    View->PostProcessSettings.bOverride_LensFlareTint=true;
    View->PostProcessSettings.LensFlareTint=FLinearColor(1.0f, 0.9f, 0.7f);
    
    // Motion blur (restrained for clarity at speed)
    View->PostProcessSettings.bOverride_MotionBlurAmount=true;
    View->PostProcessSettings.MotionBlurAmount=0.3f;
    View->PostProcessSettings.bOverride_MotionBlurMax=true;
    View->PostProcessSettings.MotionBlurMax=0.05f;
    View->PostProcessSettings.bOverride_MotionBlurPerObjectSize=true;
    View->PostProcessSettings.MotionBlurPerObjectSize=0.5f;
    
    // Ambient occlusion
    View->PostProcessSettings.bOverride_AmbientOcclusionIntensity=true;
    View->PostProcessSettings.AmbientOcclusionIntensity=0.5f;
    View->PostProcessSettings.bOverride_AmbientOcclusionRadius=true;
    View->PostProcessSettings.AmbientOcclusionRadius=200.0f;
}

void ASummitBike::LoadCockpit()
{
    TArray<uint8> Data;
    if(!FFileHelper::LoadFileToArray(Data,*(FPaths::ProjectContentDir()/TEXT("RideMedia/dash.bgra")))||Data.Num()!=720*1280*4){CameraIndex=2;return;}
    // Clip the recorded cockpit to the tank, gloves, instruments and mirror stalks.
    const FVector2D Edge[]={{0,786},{40,793},{76,783},{94,799},{127,803},{126,761},{151,758},{159,804},{195,791},{247,802},{266,751},{286,741},{308,713},{344,698},{379,699},{410,711},{435,738},{455,752},{468,787},{489,795},{497,749},{551,747},{566,756},{582,746},{593,782},{657,797},{680,776},{720,764},{720,945},{697,920},{692,887},{654,912},{628,878},{488,889},{476,955},{533,951},{551,996},{595,1072},{614,1220},{720,1140},{720,1280},{0,1280},{0,1190},{127,1192},{147,1072},{162,982},{186,957},{247,969},{226,884},{140,906},{89,896},{65,924},{0,972}};
    for(int Y=0;Y<1280;Y++){
        TArray<int> Cuts;
        FVector2D Prev=Edge[UE_ARRAY_COUNT(Edge)-1];
        for(auto V:Edge){
            if((V.Y>Y)!=(Prev.Y>Y)) Cuts.Add(int(V.X+(Y-V.Y)*(Prev.X-V.X)/(Prev.Y-V.Y)));
            Prev=V;
        }
        Cuts.Sort();
        int K=0;
        for(int X=0;X<720;X++){
            while(K<Cuts.Num()&&Cuts[K]<=X)++K;
            bool Mirror=(X+26)*(X+26)+(Y-630)*(Y-630)<4900||(X-716)*(X-716)+(Y-611)*(Y-611)<4624;
            bool Rod=(X>26&&X<135&&FMath::Abs(Y-654-.66*X)<8)||(X>574&&X<671&&FMath::Abs(Y-727+.8*(X-580))<9);
            uint8* Pixel=&Data[(Y*720+X)*4];
            Pixel[3]=((K&1)||Mirror||Rod)?255:0;
            if(Y>736&&Y<784&&X>357&&X<381&&FMath::Abs(X-361-(782-Y)*.32)<4)Pixel[0]=Pixel[1]=Pixel[2]=20;
        }
    }
    Cockpit=UTexture2D::CreateTransient(720,1280,PF_B8G8R8A8,NAME_None,Data);
    Cockpit->UpdateResource();
}

void ASummitBike::BeginPlay()
{
    Super::BeginPlay();
    
    // === PERFORMANCE CONSOLE VARIABLES ===
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.Shadow.CSM.MaxCascades"))->Set(2);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.Shadow.MaxCSMResolution"))->Set(2048);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.Shadow.DistanceScale"))->Set(0.5f);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.Shadow.CSM.BaseDynamicShadowDistance"))->Set(4000);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.TemporalAA.Upsampling"))->Set(1);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.Upscale.Quality"))->Set(2);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.BloomQuality"))->Set(2);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.DepthOfFieldQuality"))->Set(1);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.MotionBlurQuality"))->Set(1);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.AmbientOcclusionLevels"))->Set(2);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.AmbientOcclusionRadiusScale"))->Set(0.5f);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.SSR.Quality"))->Set(0);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.ReflectionCaptureResolution"))->Set(128);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.EyeAdaptationQuality"))->Set(1);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.MobileMSAA"))->Set(1);
    IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"))->Set(60);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.Mobile.EnableStaticAndCSMShadowReceivers"))->Set(1);
    IConsoleManager::Get().FindConsoleVariable(TEXT("r.Mobile.EnableMovableLightCSMShaderCulling"))->Set(1);
    
    Profile=Cast<USummitProfile>(UGameplayStatics::LoadGameFromSlot(TEXT("Summit"),0));
    if(!Profile) Profile=NewObject<USummitProfile>(this);
    LoadCockpit();
    FFileHelper::LoadFileToArray(ExhaustPCM,*(FPaths::ProjectContentDir()/TEXT("RideMedia/ride.pcm")));
    if(!Motor->Sound){
        Synth=NewObject<USoundWaveProcedural>(this);
        Synth->SetSampleRate(24000);
        Synth->NumChannels=1;
        Synth->Duration=INDEFINITELY_LOOPING_DURATION;
        Echo.SetNumZeroed(5280);
        Motor->SetSound(Synth);
        RenderMotor();
        Motor->Play();
    }
    Position.X=52000; Position.Y=Bend(Position.X)+180; Drive->Heading=atanf((Bend(Position.X+50)-Bend(Position.X-50))/100);
    SetupScenery();
    ApplyStyle();
    SetupRider();
}

namespace SummitScene {
// Night Highway Scene Groups
enum Group {
    // Road
    RoadSurface, RoadMarking, RoadShoulder,
    // Left side (land)
    Embankment, GrassVerge, StreetlightPole, StreetlightHead, StreetlightGlass,
    GuardrailPost, GuardrailBeam,
    // Right side (water)
    WaterSurface, WaterReflection,
    // Background
    MountainSilhouette, CityLights, Moon, SkyDome, Stars,
    Count
};

struct Layer {const TCHAR* Mesh; FLinearColor Tint; float Rough,Metal,Glow; int Range;};
static const Layer SceneryLayers[]={
    // Road surface - dark asphalt
    {TEXT("Cube"),{.05f,.05f,.06f},.95f,.02f,0,0},
    // Road markings - white dashed lines
    {TEXT("Cube"),{.95f,.95f,.9f},.1f,0,.2f,0},
    // Road shoulder - gravel
    {TEXT("Cube"),{.18f,.17f,.15f},.9f,0,0,0},
    // Embankment - dark grass/earth
    {TEXT("Cube"),{.08f,.12f,.06f},.95f,0,0,0},
    // Grass verge
    {TEXT("Cone"),{.06f,.1f,.04f},.9f,0,0,20000},
    // Streetlight pole - dark metal
    {TEXT("Cylinder"),{.1f,.1f,.12f},.3f,.7f,0,30000},
    // Streetlight head - warm glow
    {TEXT("Sphere"),{1.f,.85f,.5f},.1f,.2f,5.f,30000},
    // Streetlight glass
    {TEXT("Sphere"),{.9f,.8f,.6f},.05f,.1f,2.f,30000},
    // Guardrail post - galvanized steel
    {TEXT("Cylinder"),{.55f,.55f,.58f},.4f,.8f,0,30000},
    // Guardrail beam
    {TEXT("Cube"),{.5f,.5f,.53f},.3f,.7f,0,30000},
    // Water surface - dark reflective
    {TEXT("Plane"),{.02f,.03f,.08f},.05f,.95f,0,0},
    // Water reflection helper
    {TEXT("Plane"),{.1f,.15f,.3f},.1f,.8f,.5f,0},
    // Mountain silhouette
    {TEXT("Cone"),{.03f,.04f,.06f},.98f,0,0,50000},
    // City lights
    {TEXT("Cube"),{1.f,.9f,.7f},.2f,.1f,3.f,50000},
    // Moon
    {TEXT("Sphere"),{1.f,.98f,.9f},.05f,0,10.f,0},
    // Sky dome
    {TEXT("Sphere"),{.02f,.03f,.08f},.9f,0,0,0},
    // Stars
    {TEXT("Cube"),{1.f,1.f,.95f},0,0,5.f,0}
};

static UMaterialInstanceDynamic* Surface(UMeshComponent* Mesh,UMaterialInterface* Mat,float Rough,float Metal)
{
    auto* Mid=Mesh->CreateDynamicMaterialInstance(0,Mat);
    if(Mid){
        Mid->SetScalarParameterValue(TEXT("Roughness"),Rough);
        Mid->SetScalarParameterValue(TEXT("Metallic"),Metal);
    }
    return Mid;
}
}

void ASummitBike::SetupScenery()
{
    using namespace SummitScene;
    auto* Finish=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Summit/Finish.Finish"));
    auto* Road=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Summit/Road.Road"));
    auto* Sky=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Summit/Sky.Sky"));
    auto* Water=LoadObject<UMaterialInterface>(nullptr,TEXT("/Game/Summit/Water.Water"));
    TArray<UStaticMeshComponent*> Parts;
    GetComponents(Parts);
    for(auto* M:Parts){
        const FString Name=M->GetName();
        PiecesByName.Add(Name,M);
        const bool Enamel=Name==TEXT("Helmet") || Name==TEXT("Tank") || Name==TEXT("Screen");
        const bool Chrome=Name==TEXT("Pipe") || Name==TEXT("Fork") || Name==TEXT("Bar") || Name.StartsWith(TEXT("Alloy"));
        auto* Mat=Surface(M,Finish,Chrome?.22f:Enamel?.24f:Name==TEXT("Visor")?.11f:.83f,Chrome?.84f:Enamel?.38f:.025f);
        if(Mat) Mat->SetScalarParameterValue(TEXT("Grain"),Chrome?.041f:Enamel?.007f:.021f);
        if(Name==TEXT("Tail")) BrakeFinish=Mat;
    }
    Surface(Custom,Finish,.29f,.45f);
    Dome=NewObject<UStaticMeshComponent>(this);
    Dome->SetStaticMesh(LoadObject<UStaticMesh>(nullptr,TEXT("/Engine/BasicShapes/Sphere.Sphere")));
    Dome->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Dome->SetCastShadow(false);
    Dome->SetWorldScale3D(FVector(3000));
    Dome->RegisterComponent();
    SkyFinish=Dome->CreateDynamicMaterialInstance(0,Sky);
    SeaFinish=UMaterialInstanceDynamic::Create(Water,this);
    Sun=GetWorld()->SpawnActor<ADirectionalLight>();
    auto* Sunlight=CastChecked<UDirectionalLightComponent>(Sun->GetLightComponent());
    Sunlight->SetMobility(EComponentMobility::Movable);
    Sunlight->SetDynamicShadowDistanceMovableLight(4200);
    Sunlight->SetDynamicShadowCascades(2);
    Sunlight->SetCascadeDistributionExponent(2);
    Sun->SetActorRotation(FRotator(-60,135,0));
    Mist=GetWorld()->SpawnActor<AExponentialHeightFog>()->GetComponent();
    Mist->SetFogDensity(.015f);
    Mist->SetStartDistance(500);
    Mist->SetFogMaxOpacity(.85f);
    Mist->SetFogCutoffDistance(80000);
    Mist->SetFogInscatteringColor(FLinearColor(0.01f,0.015f,0.03f));
    Ambient=GetWorld()->SpawnActor<ASkyLight>()->GetLightComponent();
    Ambient->SetMobility(EComponentMobility::Movable);
    Ambient->SetIntensity(0.02f);
    Ambient->RecaptureSky();
    
    SetupNightPostProcess();
    
    for(int I=0;I<3;++I){
        auto* Strip=NewObject<UProceduralMeshComponent>(this);
        Strip->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Strip->RegisterComponent();
        Strip->SetMaterial(0,Road);
        Roads.Add(Strip);
        for(const auto& Layer:SceneryLayers){
            auto* M=NewObject<UInstancedStaticMeshComponent>(this);
            const FString Path=FString::Printf(TEXT("/Engine/BasicShapes/%s.%s"),Layer.Mesh,Layer.Mesh);
            M->SetStaticMesh(LoadObject<UStaticMesh>(nullptr,*Path));
            M->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            M->SetCanEverAffectNavigation(false);
            M->SetCastShadow(Layer.Range>=8000);
            M->RegisterComponent();
            if(Layer.Range) M->SetCullDistances(Layer.Range*4/5,Layer.Range);
            if(&Layer==&SceneryLayers[WaterSurface] || &Layer==&SceneryLayers[WaterReflection]) M->SetMaterial(0,SeaFinish);
            else if(auto* Mid=Surface(M,Finish,Layer.Rough,Layer.Metal)){
                Mid->SetVectorParameterValue(TEXT("Color"),Layer.Tint);
                Mid->SetVectorParameterValue(TEXT("Glow"),Layer.Tint*Layer.Glow);
            }
            Tiles.Add(M);
        }
    }
}

void ASummitBike::LandscapeTile(int32 N)
{
    using namespace SummitScene;
    const int Slot=(N%3+3)%3,Base=Slot*Count;
    TArray<FTransform> Instances[Count];
    TArray<FVector> Points,Normals;
    TArray<FVector2D> UV;
    TArray<FProcMeshTangent> Tangents;
    TArray<int32> Indices;
    FRandomStream R(N+8912);
    const double Start=N*50000.0;
    
    const double RHW=1200, SW=300, MarkingW=15, LW=350;
    for(int I=0;I<=250;I++){
        double X=Start+I*200;
        FVector Al(1,(Bend(X+1)-Bend(X-1))*.5,(Hill(X+1)-Hill(X-1))*.5);
        FVector Ac=FVector::CrossProduct(FVector::UpVector,Al).GetSafeNormal();
        FVector C(X,Bend(X),Hill(X));
        for(int S:{-1,1}){
            Points.Add(C+Ac*(S*(RHW+SW))); Normals.Add(FVector::UpVector); Tangents.Add(FProcMeshTangent(Al.GetSafeNormal(),false)); UV.Add(FVector2D(I*2.0,S*12.0));
            Points.Add(C+Ac*(S*RHW)); Normals.Add(FVector::UpVector); Tangents.Add(FProcMeshTangent(Al.GetSafeNormal(),false)); UV.Add(FVector2D(I*2.0,S*8.0));
        }
        int K=4*I;
        if(I){Indices.Append({K-4,K-3,K+1,K+1,K,K-4}); Indices.Append({K-2,K-1,K+3,K+3,K+2,K-2});}
    }
    Roads[Slot]->CreateMeshSection(0,Points,Indices,Normals,UV,TArray<FColor>(),Tangents,false);
    
    for(int I=0;I<100;I++){
        double X=Start+500*I;
        FVector A(X,Bend(X),Hill(X)),B(X+500,Bend(X+500),Hill(X+500));
        FVector Al=(B-A).GetSafeNormal(); FVector Ac=FVector::CrossProduct(FVector::UpVector,Al).GetSafeNormal();
        FVector Cen=(A+B)*0.5;
        FQuat BR=FRotationMatrix::MakeFromXZ(Al,FVector::UpVector).ToQuat();
        double Run=(B-A).Size();
        
        Instances[Embankment].Add(FTransform(BR,Cen+Ac*(-1500)+FVector(0,0,-200),FVector(20,60,4)));
        if(I%3==0)for(int g=0;g<5;g++){double Y=-1300+R.RandRange(-100,100),Z=R.RandRange(-50,50);Instances[GrassVerge].Add(FTransform(BR*FRotator(R.RandRange(-10,10),0,R.RandRange(-5,5)).Quaternion(),Cen+Ac*Y+FVector(0,0,Z),FVector(R.RandRange(8,15),R.RandRange(8,15),R.RandRange(20,40))*0.01));}
        if(I%1==0){double PY=-1100,PZ=200;Instances[StreetlightPole].Add(FTransform(BR,Cen+Ac*PY+FVector(0,0,PZ),FVector(2,2,1200)*0.01));Instances[StreetlightHead].Add(FTransform(BR*FRotator(0,-90,0).Quaternion(),Cen+Ac*(PY-50)+FVector(0,0,PZ+1000),FVector(80,40,40)*0.01));Instances[StreetlightHead].Add(FTransform(BR*FRotator(0,90,0).Quaternion(),Cen+Ac*(PY+50)+FVector(0,0,PZ+1000),FVector(80,40,40)*0.01));Instances[StreetlightGlass].Add(FTransform(BR*FRotator(0,-90,0).Quaternion(),Cen+Ac*(PY-50)+FVector(0,0,PZ+1000),FVector(60,30,30)*0.01));Instances[StreetlightGlass].Add(FTransform(BR*FRotator(0,90,0).Quaternion(),Cen+Ac*(PY+50)+FVector(0,0,PZ+1000),FVector(60,30,30)*0.01));}
        double GY=1100,GZ=50;
        if(I%1==0){for(int p=0;p<5;p++){double PX=-Run*0.5+p*Run*0.25;FVector PP=Cen+Al*PX+Ac*GY+FVector(0,0,GZ);Instances[GuardrailPost].Add(FTransform(BR*FRotator(0,90,0).Quaternion(),PP,FVector(3,3,80)*0.01));}for(int b=0;b<3;b++){double BZ=GZ+30+b*25;Instances[GuardrailBeam].Add(FTransform(BR,Cen+Ac*GY+FVector(0,0,BZ),FVector(Run*0.5,5,10)*0.01));}}
        if(I==0){Instances[WaterSurface].Add(FTransform(BR,Cen+Ac*5000+FVector(0,0,-50),FVector(Run,10000,1)*0.01));Instances[WaterReflection].Add(FTransform(BR,Cen+Ac*5000+FVector(0,0,-49),FVector(Run,10000,1)*0.01));}
        if(I%20==0)for(int m=0;m<3;m++){double MY=R.RandRange(-8000,8000),MZ=R.RandRange(500,3000),MH=R.RandRange(2000,6000),MW=R.RandRange(3000,8000);Instances[MountainSilhouette].Add(FTransform(BR*FRotator(0,R.RandRange(-30,30),0).Quaternion(),Cen+Ac*MY+FVector(R.RandRange(-1000,1000),0,MZ),FVector(MW,MW,MH)*0.01));}
        if(I%10==0)for(int c=0;c<20;c++){double LY=R.RandRange(-5000,5000),LX=R.RandRange(-Run*0.5,Run*0.5),LZ=R.RandRange(100,1000);Instances[CityLights].Add(FTransform(BR,Cen+Al*LX+Ac*LY+FVector(0,0,LZ),FVector(R.RandRange(20,80),R.RandRange(20,80),R.RandRange(10,50))*0.01));}
    }
    for(int J=0;J<Count;J++){auto* M=Tiles[Base+J].Get();if(M){M->ClearInstances();if(Instances[J].Num())M->AddInstances(Instances[J],false,false,false);}}
}

void ASummitBike::UpdateView(float Dt,float Pitch,float Yaw,float Roll)
{
    const float Pace=FMath::Clamp(Drive->Speed/48.f,0.f,1.f);
    const bool Cut=CameraIndex!=PriorView;
    PriorView=CameraIndex;
    float Fov=CameraIndex==0?82+6*Pace:CameraIndex==1?75:CameraIndex==2?72+9*Pace:68;
    View->SetFieldOfView(Cut?Fov:FMath::FInterpTo(View->FieldOfView,Fov,Dt,4));
    if(CameraIndex<2){
        if(CameraIndex==0){
            // First-person cockpit view - position at rider eye level
            // Rider hip at (-22, 0, 43), shoulder ~42cm above, head ~21cm above shoulder
            // Eye level approximately at hip + (0, 0, 43 + 42 + 21 - 5) = (-22, 0, 101) local
            // But we want it slightly forward and centered on handlebars
            FVector EyeLocal = FVector(-10, 0, 105); // Near handlebar height, slightly forward
            View->SetRelativeLocation(EyeLocal);
            // Slight head bob at idle
            float IdleBob = (Drive->Speed < 1.0f) ? 1.3f * sin(Time * 7.0f) : 0.0f;
            View->SetRelativeLocation(EyeLocal + FVector(0, 0, IdleBob));
            // Look direction follows bike with slight lead for steering
            View->SetWorldRotation(FRotator(Pitch - 4, Yaw + Steer * 1.5f, Roll * 0.1f));
        }else{
            View->SetRelativeLocation(FVector(0,0,86));
            View->SetWorldRotation(FRotator(Pitch-17,Yaw+Steer*2,Roll*.16));
        }
    }else{
        const bool Film=CameraIndex==3;
        const FVector Ahead=FRotator(Pitch,Yaw,0).Vector();
        const FVector Right=FRotator(0,Yaw,0).RotateVector(FVector::RightVector);
        float Travel=Film?Time*.22f:0;
        double Back=Film?510*cos(Travel):560+55*Pace;
        double Side=Film?427*sin(Travel):Roll*.65;
        double Lift=Film?122+79*sin(Travel*.63):137+23*Pace;
        FVector Ideal=Position-Ahead*Back+Right*Side+FVector(0,0,Lift);
        CameraPos=Cut?Ideal:FMath::VInterpTo(CameraPos,Ideal,Dt,Film?6:11);
        // Limit trailing distance at speed. Keep the lens inside the road corridor.
        CameraPos=Ideal+(CameraPos-Ideal).GetClampedToMaxSize(Film?119:86);
        const double Mid=Bend(CameraPos.X),Ground=Hill(CameraPos.X);
        CameraPos.Y=FMath::Clamp(CameraPos.Y,Mid-458,Mid+458);
        CameraPos.Z=FMath::Clamp(CameraPos.Z,Ground+48,Ground+446);
        FVector Target=Position+FVector(0,0,Film?21:8)+Ahead*(Film?10:100+Pace*69);
        FRotator Aim=(Target-CameraPos).Rotation();
        Bank=FMath::FInterpTo(Bank,Roll*.035f,Dt,5);
        Aim.Roll=Film?0:Bank;
        View->SetWorldLocationAndRotation(CameraPos,Aim);
    }
    // === NIGHT SCENE - Fixed moon position (upper right per JSON reference) ===
    // Moon at azimuth ~315° (NW), elevation ~60° - upper right of screen
    const float MoonElevation = 60.0f;
    const float MoonAzimuth = 315.0f; // Upper right
    FVector MoonDir = FRotator(MoonElevation, MoonAzimuth, 0).Vector();
    
    // Moon light (directional light acting as moonlight)
    Sun->SetActorRotation(FRotator(-MoonElevation, MoonAzimuth + 180, 0));
    Sun->GetLightComponent()->SetIntensity(0.8f); // Dim moonlight
    Sun->GetLightComponent()->SetLightColor(FLinearColor(0.8f, 0.85f, 1.0f)); // Cool blue-white
    auto* DirLightComp = Cast<UDirectionalLightComponent>(Sun->GetLightComponent());
    if (DirLightComp)
    {
        DirLightComp->SetDynamicShadowDistanceMovableLight(5000);
        DirLightComp->SetDynamicShadowCascades(2);
    }
    
    // Sky dome follows player
    Dome->SetWorldLocation(Position);
    
    // Update sky material with moon direction
    if (SkyFinish)
    {
        SkyFinish->SetVectorParameterValue(TEXT("SunDir"), FVector(MoonDir.X, MoonDir.Y, MoonDir.Z));
        SkyFinish->SetVectorParameterValue(TEXT("MoonDir"), FVector(MoonDir.X, MoonDir.Y, MoonDir.Z));
        SkyFinish->SetScalarParameterValue(TEXT("MoonElevation"), MoonElevation);
        SkyFinish->SetScalarParameterValue(TEXT("MoonIntensity"), 1.0f);
    }
    
    // Water material gets moon direction for reflections
    if (SeaFinish)
    {
        SeaFinish->SetVectorParameterValue(TEXT("SunDir"), FVector(MoonDir.X, MoonDir.Y, MoonDir.Z));
        SeaFinish->SetVectorParameterValue(TEXT("MoonDir"), FVector(MoonDir.X, MoonDir.Y, MoonDir.Z));
        SeaFinish->SetScalarParameterValue(TEXT("MoonIntensity"), 1.0f);
        SeaFinish->SetScalarParameterValue(TEXT("Roughness"), 0.05f); // Calm water for mirror reflections
    }
    
    // Night fog - dark blue inscattering
    Mist->SetFogInscatteringColor(FLinearColor(0.01f, 0.015f, 0.03f));
    Mist->SetFogDensity(0.015f);
    Mist->SetStartDistance(500);
    Mist->SetFogMaxOpacity(0.85f);
    Mist->SetFogCutoffDistance(80000);
    
    // Ambient sky light (very dim for night)
    Ambient->SetIntensity(0.02f);
    Ambient->RecaptureSky();
    
    // Headlight
    if (BrakeFinish) BrakeFinish->SetVectorParameterValue(TEXT("Glow"), FLinearColor(1, .008f, .003f) * (.8f + Brake * 6));
    
    // Streetlight glow would be handled by emissive materials on StreetlightHead instances
}

bool ASummitBike::Save(){return Profile && UGameplayStatics::SaveGameToSlot(Profile,TEXT("Summit"),0);}
void ASummitBike::EndPlay(const EEndPlayReason::Type Reason){Save();Super::EndPlay(Reason);}
void ASummitBike::Pose(float Dt)
{
    const auto& A=Profile->Setup;
    float Tuck=FMath::Clamp(Drive->Speed*.022f-Drive->Accel*.025f,0.f,1.f);
    float Look=FMath::Clamp(Drive->Turn*31.f,-24.f,24.f);
    FVector Hip(-22+A[13],0,43+A[14]);
    FVector Shoulder=Hip+FVector(7+14*Tuck,Look*.26,42-8*Tuck);
    FVector Head=Shoulder+FVector(9,Look*.12,21);
    FVector Bar=PiecesByName.FindChecked(TEXT("Handlebar"))->GetRelativeLocation();
    auto Link=[](UStaticMeshComponent* M,FVector From,FVector To){
        FVector Axis=To-From;
        M->SetRelativeLocationAndRotation((From+To)*.5,Axis.Rotation());
        M->SetRelativeScale3D(FVector((Axis.Size()+8)*.01,.165,.165));
    };
    for(auto& Pair:PiecesByName){
        const FString& N=Pair.Key;
        auto* M=Pair.Value;
        FVector At=M->GetRelativeLocation();
        
        // === WHEELS & BRAKE DISCS ===
        bool FrontWheel = N=="FrontWheel" || N=="FrontTire" || N=="FrontDisc";
        bool RearWheel = N=="RearWheel" || N=="RearTire" || N=="RearDisc";
        if(FrontWheel || RearWheel){
            bool bFront = FrontWheel;
            At.Z = -21 + 100 * (bFront ? Drive->FrontTravel : Drive->RearTravel);
            M->SetRelativeLocation(At);
            // Spin rotation
            float SpinAngle = bFront ? Drive->FrontWheelSpin : Drive->RearWheelSpin;
            M->SetRelativeRotation(FRotator(SpinAngle, 0, 90));
        }
        // === FRONT FORK SLIDERS & LOWERS ===
        else if(N.Contains("ForkSlider") || N.Contains("ForkLower")){
            bool bRight = N.Contains("R");
            FVector ForkTop = bRight ? FVector(Bar.X, 10.5, Bar.Z) : FVector(Bar.X, -10.5, Bar.Z);
            FVector ForkBottom = FVector(72+A[15], At.Y, -21 + 100 * Drive->FrontTravel);
            Link(M, ForkTop, ForkBottom);
        }
        // === FORK GAITERS ===
        else if(N.Contains("ForkGaiter")){
            bool bRight = N.Contains("R");
            FVector GaiterTop = bRight ? FVector(63, 10.5, 15) : FVector(63, -10.5, 15);
            FVector GaiterBottom = FVector(70, At.Y, -5 + 100 * Drive->FrontTravel * 0.5f);
            Link(M, GaiterTop, GaiterBottom);
        }
        // === REAR SHOCKS ===
        else if(N.Contains("RearShock")){
            bool bRight = N.Contains("R");
            FVector ShockTop = bRight ? FVector(-35, 14, 10) : FVector(-35, -14, 10);
            FVector ShockBottom = FVector(-72, At.Y, -8 + 100 * Drive->RearTravel);
            Link(M, ShockTop, ShockBottom);
        }
        // === SWINGARM ===
        else if(N.Contains("Swingarm")){
            bool bRight = N.Contains("R");
            FVector Pivot = FVector(-20, 0, -8);
            FVector Axle = FVector(-72, bRight ? 8 : -8, -21 + 100 * Drive->RearTravel);
            Link(M, Pivot, Axle);
        }
        // === CHAIN ADJUSTERS ===
        else if(N=="ChainAdjusterL" || N=="ChainAdjusterR"){
            bool bRight = N=="ChainAdjusterR";
            FVector AdjusterPos = FVector(-68, bRight ? 12 : -12, -12 + 100 * Drive->RearTravel * 0.3f);
            M->SetRelativeLocation(AdjusterPos);
        }
        // === ORIGINAL WHEEL PARTS (for backward compat) ===
        else if(N=="Front" || N=="Rear" || N.StartsWith("Alloy1_") || N.StartsWith("Alloy-1_")){
            bool bFront = N=="Front" || N.StartsWith("Alloy1_");
            At.Z = -21 + 100 * (bFront ? Drive->FrontTravel : Drive->RearTravel);
            M->SetRelativeLocation(At);
            int Blade = N.Find(TEXT("Blade"));
            if(Blade>=0) M->SetRelativeRotation(FRotator(Drive->Spin+14+60*FCString::Atoi(*N.Mid(Blade+5)),0,0));
            else M->SetRelativeRotation(FRotator(Drive->Spin,0,90));
        }
        // === FORK LEGS (old AlloyFork) ===
        else if(N.StartsWith("AlloyFork") || N=="AlloyRight" || N=="AlloyLeft"){
            bool bFront = N.StartsWith("AlloyFork");
            FVector End((bFront?1:-1)*(72+A[15]), At.Y, -21+100*(bFront?Drive->FrontTravel:Drive->RearTravel));
            Link(M, bFront?FVector(Bar.X,At.Y,Bar.Z):FVector(-4,At.Y,-6), End);
            M->SetRelativeScale3D(FVector(M->GetRelativeScale3D().X,.06,.07));
        }
        // === RIDER ===
        else if(N=="Coat") M->SetRelativeLocationAndRotation((Hip+Shoulder)*.5, FRotator(-12-20*Tuck,0,0));
        else if(N=="Yoke") M->SetRelativeLocation(Shoulder-FVector(5,0,5));
        else if(N=="Helmet" || N=="Visor"){
            FRotator Face(-5*Tuck, Look, 0);
            M->SetRelativeLocationAndRotation(Head+Face.RotateVector(N=="Helmet"?FVector::ZeroVector:FVector(7,0,2)), Face);
        }
        else if(N.EndsWith("Arm")){
            double Side=FMath::Sign(At.Y);
            Link(M, Shoulder+FVector(0,Side*17,0), Bar+FVector(0,Side*35,0));
        }
        else if(N.EndsWith("Leg")) Link(M, Hip+FVector(0,At.Y,0), FVector(1,At.Y,-14));
    }
}

// === RIDER SYSTEM ===
void ASummitBike::SetupRider()
{
    // Create rider skeletal mesh component
    RiderMesh = NewObject<USkeletalMeshComponent>(this, TEXT("RiderMesh"));
    if (RiderMesh)
    {
        RiderMesh->SetupAttachment(RootComponent);
        RiderMesh->SetRelativeLocation(FVector(-22, 0, 43)); // Hip position
        RiderMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        RiderMesh->SetCastShadow(true);
        RiderMesh->RegisterComponent();
        
        // Load a default rider mesh (would be set in editor or via garage)
        // static ConstructorHelpers::FObjectFinder<USkeletalMesh> RiderMeshAsset(TEXT("/Game/Summit/Rider/RiderMesh.RiderMesh"));
        // if (RiderMeshAsset.Succeeded()) RiderMesh->SetSkeletalMesh(RiderMeshAsset.Object);
    }
    
    // Create Control Rig component for IK
    RiderControlRig = NewObject<UControlRigComponent>(this, TEXT("RiderControlRig"));
    if (RiderControlRig && RiderMesh)
    {
        RiderControlRig->SetupAttachment(RiderMesh);
        // Control Rig asset would be assigned in editor: /Game/Summit/Rider/RiderControlRig.RiderControlRig
        RiderControlRig->RegisterComponent();
    }
    
    // Initialize IK targets
    LeftHandTarget = FTransform::Identity;
    RightHandTarget = FTransform::Identity;
    LeftFootTarget = FTransform::Identity;
    RightFootTarget = FTransform::Identity;
    HipTarget = FTransform::Identity;
}

void ASummitBike::UpdateRiderIK(float Dt)
{
    if (!RiderMesh || !RiderControlRig) return;
    
    // Get key bike positions for IK targets
    FVector BarPos = FVector::ZeroVector;
    FVector LeftPegPos = FVector::ZeroVector;
    FVector RightPegPos = FVector::ZeroVector;
    FVector SeatPos = FVector::ZeroVector;
    
    if (auto* Bar = PiecesByName.Find("Handlebar")) BarPos = (*Bar)->GetComponentLocation();
    if (auto* PegL = PiecesByName.Find("FootPegL")) LeftPegPos = (*PegL)->GetComponentLocation();
    if (auto* PegR = PiecesByName.Find("FootPegR")) RightPegPos = (*PegR)->GetComponentLocation();
    if (auto* Seat = PiecesByName.Find("Seat")) SeatPos = (*Seat)->GetComponentLocation();
    
    // Convert to local space
    FTransform BikeTransform = GetActorTransform();
    LeftHandTarget.SetLocation(BikeTransform.InverseTransformPosition(BarPos + FVector(0, -35, 0)));
    RightHandTarget.SetLocation(BikeTransform.InverseTransformPosition(BarPos + FVector(0, 35, 0)));
    LeftFootTarget.SetLocation(BikeTransform.InverseTransformPosition(LeftPegPos));
    RightFootTarget.SetLocation(BikeTransform.InverseTransformPosition(RightPegPos));
    HipTarget.SetLocation(BikeTransform.InverseTransformPosition(SeatPos + FVector(0, 0, 10)));
    
    // Orient hands to grip handlebars
    FRotator GripRot = FRotator(0, 90, -30); // Wrist rotated to grip
    LeftHandTarget.SetRotation(GripRot.Quaternion());
    RightHandTarget.SetRotation(FRotator(0, -90, 30).Quaternion());
    
    // Feet on pegs
    LeftFootTarget.SetRotation(FRotator(-90, 0, 0).Quaternion());
    RightFootTarget.SetRotation(FRotator(-90, 0, 0).Quaternion());
    
    // Hip on seat
    HipTarget.SetRotation(FRotator(0, 0, 0).Quaternion());
    
    // Apply IK targets to Control Rig (if using Control Rig)
    // This would be done via Control Rig's SetControlTransform or similar
    // For now, we'll use the legacy procedural rider in Pose() and 
    // the Control Rig would override in the animation blueprint
}

void ASummitBike::UpdateRiderAnimation(float Dt)
{
    if (!RiderMesh) return;
    
    // Calculate rider lean (counter-lean at low speed, into turn at speed)
    float SpeedFactor = FMath::Clamp(Drive->Speed / 20.0f, 0.0f, 1.0f);
    float TargetLean = Drive->Lean * SpeedFactor; // Lean with bike at speed
    
    // At low speed, rider counter-leans to balance
    if (Drive->Speed < 5.0f)
    {
        TargetLean = -Drive->Lean * 0.5f;
    }
    
    RiderLean = FMath::FInterpTo(RiderLean, TargetLean, Dt, 5.0f);
    
    // Calculate tuck (aerodynamic position at high speed)
    float TargetTuck = FMath::Clamp(Drive->Speed * 0.01f - Drive->Accel * 0.015f, 0.0f, 1.0f);
    RiderTuck = FMath::FInterpTo(RiderTuck, TargetTuck, Dt, 3.0f);
    
    // Head look-ahead (look into turn)
    float TargetHeadLook = FMath::Clamp(Drive->Turn * 40.0f, -30.0f, 30.0f);
    RiderHeadLook = FMath::FInterpTo(RiderHeadLook, TargetHeadLook, Dt, 8.0f);
    
    // Braking weight transfer (rider shifts forward under hard braking)
    float BrakeShift = Brake > 0.5f ? FMath::Clamp(Brake * 0.3f, 0.0f, 0.3f) : 0.0f;
    
    // These values would be passed to the Control Rig or Animation Blueprint
    // via curve values or custom attributes
}

void ASummitBike::NextView(){CameraIndex=(CameraIndex+1)%4;ApplyStyle();}

static const TCHAR* Buttons[]={TEXT("CAM"),TEXT("STEER"),TEXT("SHIFT"),TEXT("-"),TEXT("+"),TEXT("BEAM"),TEXT("GARAGE")};
void ASummitBike::ReadControls()
{
    auto* PC=Cast<APlayerController>(GetController());
    if(!PC) return;
    Gas=PC->IsInputKeyDown(EKeys::W);
    Brake=PC->IsInputKeyDown(EKeys::S);
    Steer=float(PC->IsInputKeyDown(EKeys::D))-float(PC->IsInputKeyDown(EKeys::A));
    if(Profile->Mode==2){
        FVector Tilt,Rate,Gravity,Accel;
        PC->GetInputMotionState(Tilt,Rate,Gravity,Accel);
        float Roll=Tilt.Z;
        Steer=FMath::Sign(Roll)*FMath::Max(0.f,FMath::Abs(Roll)-Profile->DeadZone)*Profile->Sensitivity;
    }
    if(PC->WasInputKeyJustPressed(EKeys::C)) NextView();
    int32 W,H;
    PC->GetViewportSize(W,H);
    if(!W||!H) return;
    for(int I=0;I<10;++I){
        float X,Y; bool Held;
        PC->GetInputTouchState(ETouchIndex::Type(I),X,Y,Held);
        bool Tap=Held&&!Down[I]; Down[I]=Held;
        if(!Held) continue;
        X/=W;Y/=H;
        if(Tap && Y<.14f){
            switch(int(X*7)){
                case 0:NextView();break;
                case 1:Profile->Mode=(Profile->Mode+1)%3;break;
                case 2:Profile->Manual=!Profile->Manual;break;
                case 3:Drive->Gear=FMath::Max(1,Drive->Gear-1);break;
                case 4:Drive->Gear=FMath::Min(6,Drive->Gear+1);break;
                case 5:High=!High;break;
                case 6:Media(3);break;
            }
        }
        if(Tap && Y>=.71f && Y<.81f && X>=.4f && X<.6f) Media(4);
        if(Tap && Y>=.81f && Y<.96f && X>=.41f && X<.59f) Media(X<.47f?0:X<.53f?1:2);
        if(Y<.55f) continue;
        float Pressure=FMath::Clamp((1-Y)*2.5f,0.f,1.f);
        if(X>.8f) Gas=Pressure;
        else if(X>.6f) Brake=Pressure;
        else if(X<.4f && Profile->Mode!=2) Steer=Profile->Mode?(X-.2f)*5:(X<.2f?-1:1);
    }
    Steer=FMath::Clamp(Steer,-1.f,1.f);
}

void ASummitBike::Tick(float Dt)
{
    Super::Tick(Dt);
    ReadControls();
#if WITH_EDITOR
    static const bool Capture=FParse::Param(FCommandLine::Get(),TEXT("SummitCheck"));
    static int PreviewFrame=0;
    if(Capture){
        if(!GShaderCompilingManager || !GShaderCompilingManager->IsCompiling()) ++PreviewFrame;
        else PreviewFrame=0;
        if(PreviewFrame==30||PreviewFrame==120){
            FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir()/(PreviewFrame==30?TEXT("Ridge.png"):TEXT("Coast.png")),false,false);
        }
        if(PreviewFrame>=60){
            Position.X=72100;Position.Y=Bend(Position.X);
            Drive->Heading=.05f;CameraIndex=3;Time=21.42f;
        }else Time=0;
        if(PreviewFrame>145)FPlatformMisc::RequestExit(false);
    }
#endif
    Time+=Dt;
    if(InMenu){Gas=0;Brake=0;Steer=0;}
    else Accumulator+=FMath::Min(Dt,.1f);
    constexpr float Step=1.f/120;
    while(Accumulator>=Step){
        Drive->Step(Step,Gas,Brake,Steer,Profile,Position);
        Accumulator-=Step;
    }
    int N=FMath::FloorToInt(Position.X/50000);
    if(Tile!=N){
        for(int I=N-1;I<=N+1;++I) if(FMath::Abs(I-Tile)>1) LandscapeTile(I);
        Tile=N;
    }
    float Yaw=FMath::RadiansToDegrees(Drive->Heading);
    float Pitch=FMath::RadiansToDegrees(atanf((Hill(Position.X+75)-Hill(Position.X-75))/150))
        +39*(Drive->Rear-Drive->Front);
    // Keep the steering solver independent of the visible bank. Ease out at low speed.
    const float CornerG=Drive->Speed*Drive->Turn/9.81f;
    const float DesiredBank=FMath::Clamp(-20.f*CornerG,-18.f,18.f);
    VisualBank=FMath::FInterpTo(VisualBank,DesiredBank,Dt,9.f);
    const float Roll=VisualBank;
    SetActorLocationAndRotation(Position,FRotator(Pitch,Yaw,Roll));
    Pose(Dt);
    UpdateRiderIK(Dt);
    UpdateRiderAnimation(Dt);
    UpdateView(Dt,Pitch,Yaw,Roll);
    Lamp->SetAttenuationRadius(High?6500:3000);
    Lamp->SetIntensity(High?90000:35000);
    if(Synth) RenderMotor();
    else {
        Motor->SetFloatParameter(TEXT("RPM"),Drive->RPM);
        Motor->SetFloatParameter(TEXT("Throttle"),Gas);
        Motor->SetIntParameter(TEXT("Zone"),Zone(Position.X));
    }
    if(Time>=NextSave){ Save();NextSave=Time+30; }
#if PLATFORM_ANDROID
    if(JNIEnv* Env=FAndroidApplication::GetJavaEnv()){
        if(Time>=NextMix){
            NextMix=Time+.08f;
            static jmethodID Mix=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,"rideMix","(FF)V",false);
            FJavaWrapper::CallVoidMethod(Env,FJavaWrapper::GameActivityThis,Mix,Drive->RPM,Gas);
        }
        static jmethodID Poll=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,"ridePoll","()Ljava/lang/String;",false);
        jstring Result=(jstring)FJavaWrapper::CallObjectMethod(Env,FJavaWrapper::GameActivityThis,Poll);
        if(Result){
            const jchar* Utf=Env->GetStringChars(Result,nullptr);
            FString Value(Env->GetStringLength(Result),reinterpret_cast<const UTF16CHAR*>(Utf));
            Env->ReleaseStringChars(Result,Utf);
            Env->DeleteLocalRef(Result);
            if(Value.StartsWith(TEXT("T:"))) Track=Value.Mid(2,20);
            else if(Value.StartsWith(TEXT("P:"))) InMenu=Value==TEXT("P:1");
            else if(Value.StartsWith(TEXT("V:"))) Motor->SetVolumeMultiplier(FCString::Atof(*Value.Mid(2)));
            else if(Value.StartsWith(TEXT("N:"))){Profile->Rider=Value.Mid(2,24);Save();}
            else if(Value.StartsWith(TEXT("S:"))){
                TArray<FString> Fields;
                Value.Mid(2).ParseIntoArray(Fields,TEXT(","));
                if(Fields.Num()==20){
                    Profile->Setup.Reset();
                    for(const auto& Field:Fields) Profile->Setup.Add(FCString::Atoi(*Field));
                    ApplyStyle(); Save();
                }
            }else if(Value==TEXT("M:1")){
                static jmethodID Fetch=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,"rideMesh","()[F",false);
                auto Raw=(jfloatArray)FJavaWrapper::CallObjectMethod(Env,FJavaWrapper::GameActivityThis,Fetch);
                if(Raw){
                    TArray<float> Data;
                    Data.SetNumUninitialized(Env->GetArrayLength(Raw));
                    Env->GetFloatArrayRegion(Raw,0,Data.Num(),Data.GetData());
                    Env->DeleteLocalRef(Raw);
                    LoadTriangles(Data);
                }
            }else Imported(FCString::Atoi(*Value),Value.Mid(2));
        }
    }
#endif
}

// Mono four-stroke twin approximation. Keep a bounded queue on the game thread.
void ASummitBike::RenderMotor()
{
    if(LastGas-Gas>.55f && Drive->RPM>4800) Pop=.65f;
    LastGas=Gas;
    const int Scene=Zone(Position.X);
    const int Delay=Scene==3?1740:Scene==2?960:5100;
    const float Wet=Scene==3?.48f:Scene==0?.24f:Scene==2?.12f:0;
    int16 Samples[256];
    for(int Bytes=Synth->GetAvailableAudioByteCount();Bytes<4096;Bytes+=sizeof(Samples)){
        for(auto& Sample:Samples){
            FilteredRPM+=(Drive->RPM-FilteredRPM)*.0015f;
            Phase+=FilteredRPM/1440000.f;
            if(Phase>=1) Phase-=1;
            const float T=Phase*2*PI;
            const float Air=Noise.FRandRange(-1,1);
            float Out=(.22f+.29f*Gas)*(sinf(T)+.39f*sinf(2*T)+.21f*sinf(5*T))
                +Air*(Pop+.0015f*Drive->Speed);
            if(ExhaustPCM.Num()>=432000){
                // Blend two portions of the recording with overlapping seams at 24 kHz.
                const int16* PCM=reinterpret_cast<const int16*>(ExhaustPCM.GetData());
                auto Read=[&](int Base){
                    int I=int(LoopPos);
                    auto At=[&](int J){return FMath::Lerp(float(PCM[Base+J]),float(PCM[Base+J+1]),LoopPos-I);};
                    return FMath::Lerp(At(I),At(I-33600),FMath::SmoothStep(30000.f,33600.f,LoopPos));
                };
                LoadLevel+=(Gas-LoadLevel)*.0009f;
                float Rev=FMath::Clamp((FilteredRPM-1200)/8500,0.f,1.f);
                float Signal=FMath::Lerp(Read(175000),Read(77500),LoadLevel);
                Out=Signal*(.55f+.72f*LoadLevel+.23f*Rev)/16000.f+Air*(Pop+.0007f*Drive->Speed);
                LoopPos+=.64f+.81f*Rev+.11f*LoadLevel;
                if(LoopPos>=33600)LoopPos-=33600;
            }
            Pop*=.998f;
            Out+=Wet*Echo[(Cursor+Echo.Num()-Delay)%Echo.Num()];
            Echo[Cursor]=Out;
            Cursor=(Cursor+1)%Echo.Num();
            Sample=int16(21000*tanhf(Out));
        }
        Synth->QueueAudio(reinterpret_cast<uint8*>(Samples),sizeof(Samples));
    }
}

void ASummitBike::Media(int32 Command)
{
#if PLATFORM_ANDROID
    JNIEnv* Env=FAndroidApplication::GetJavaEnv();
    static jmethodID Send=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,"rideMedia","(I)V",false);
    FJavaWrapper::CallVoidMethod(Env,FJavaWrapper::GameActivityThis,Send,Command);
#endif
}

void ASummitBike::Pick(int32 Kind)
{
#if PLATFORM_ANDROID
    if(Kind<0||Kind>6)return;
    JNIEnv* Env=FAndroidApplication::GetJavaEnv();
    static jmethodID Open=FJavaWrapper::FindMethod(Env,FJavaWrapper::GameActivityClassID,"ridePick","(I)V",false);
    FJavaWrapper::CallVoidMethod(Env,FJavaWrapper::GameActivityThis,Open,Kind);
#endif
}

void ASummitHUD::DrawHUD()
{
    Super::DrawHUD();
    auto* Bike=Cast<ASummitBike>(GetOwningPawn());
    if(!Bike||!Bike->Profile||!Canvas)return;
    const float W=Canvas->SizeX,H=Canvas->SizeY,K=W/910.f;
    const bool Film=Bike->CameraIndex==3;
    
    // === FIRST-PERSON COCKPIT INSTRUMENT CLUSTER ===
    if(Bike->CameraIndex==0){
        DrawCockpitCluster(Bike, W, H, K);
    }
    
    // === TOUCH UI BUTTONS (for mobile) ===
    const FLinearColor Mint(.56f,1,.87f),White(.96f,.985f,1),Orange(1,.43f,.095f);
    auto Button=[&](float X,float Y,float Width,float Height,const FString& Title,bool Active=false){
        float TW,TH;
        GetTextSize(Title,TW,TH,nullptr,K);
        const float Left=X*W,Top=Y*H,BW=W*Width,BH=H*Height;
        DrawRect(FLinearColor(.004f,.012f,.021f,Film?.28f:.59f),Left,Top,BW,BH);
        if(Active)DrawRect(Orange,Left,Top+BH-3,BW,3);
        DrawText(Title,Active?Orange:White,Left+(BW-TW)*.5f,Top+(BH-TH)*.5f,nullptr,K);
    };
    for(int I=0;I<7;++I){
        FString Text=Buttons[I];
        if(I==1) Text=Bike->Profile->Mode==0?TEXT("STEER"):Bike->Profile->Mode==1?TEXT("DRAG"):TEXT("TILT");
        if(I==2) Text=Bike->Profile->Manual?TEXT("MANUAL"):TEXT("AUTO");
        if(I==5) Text=Bike->High?TEXT("HIGH"):TEXT("LOW");
        Button(I/7.f+.008f,.025f,.126f,.074f,Text,I==0||(I==5&&Bike->High));
    }
    
    // === HUD INFO (non-film cameras) ===
    if(!Film && Bike->CameraIndex != 0){
        DrawRect(FLinearColor(.006f,.016f,.023f,.68f),W*.752f,H*.119f,W*.24f,H*.102f);
        DrawText(FString::Printf(TEXT("%03.0f km/h     %s%d    %.1f km"),Bike->Drive->Speed*3.6,Bike->Profile->Manual?TEXT("M"):TEXT("A"),Bike->Drive->Gear,Bike->Profile->Km),White,W*.764f,H*.128f,nullptr,K);
        DrawText(FString::Printf(TEXT("%04.0f rpm"),Bike->Drive->RPM),Mint,W*.764f,H*.169f,nullptr,K*.88f);
        DrawRect(Orange,W*.752f,H*.217f,W*.24f*Bike->Drive->RPM/11000,.005f*H);
    }
    
    if(Bike->Profile->Mode==0){
        Button(.018f,.793f,.154f,.167f,TEXT("<   LEFT"),Bike->Steer<0);
        Button(.218f,.793f,.154f,.167f,TEXT("RIGHT   >"),Bike->Steer>0);
    }else Button(.018f,.793f,.354f,.167f,Bike->Profile->Mode==1?TEXT("<     DRAG     >"):TEXT("TILT"));
    Button(.625f,.793f,.154f,.167f,TEXT("BRAKE"),Bike->Brake>.01f);
    Button(.825f,.793f,.154f,.167f,TEXT("GAS"),Bike->Gas>.01f);
    Button(.419f,.747f,.162f,.059f,Bike->Track.IsEmpty()?TEXT("MUSIC"):Bike->Track.Left(14));
    Button(.416f,.82f,.047f,.101f,TEXT("|<"));
    Button(.476f,.82f,.047f,.101f,TEXT(">II"));
    Button(.536f,.82f,.047f,.101f,TEXT(">|"));
}

// Garage schema shared with rideSetup in Ride_UPL.xml. Distances in cm.
void ASummitBike::ApplyStyle()
{
    auto& A=Profile->Setup;
    if(A.Num()!=20) A={0,0,2,4,180,85,100,200,5,100,0,0,0,0,0,0,0,0,0,0};
    Profile->MaxKph=A[4]; Profile->TorqueNm=A[5]; Profile->Handling=A[6]*.01f;
    Profile->Sensitivity=A[7]*.01f; Profile->DeadZone=A[8]*.01f;
    const FLinearColor Palette[]={FLinearColor(1,.11f,.015f),FLinearColor(.02f,.28f,1),FLinearColor(.9f,.93f,1),
        FLinearColor(.03f,.72f,.4f),FLinearColor(.035f,.043f,.055f),FLinearColor(1,.62f,.025f)};
    auto Color=[&](int Slot){return Palette[FMath::Clamp(A[Slot],0,5)];};
    const FLinearColor TankBlack(0.02f,.025f,.03f), Chrome(.95f,.95f,.98f), BrushedAlu(.72f,.74f,.78f),
        TireBlack(.05f,.05f,.05f), MatteBlack(.08f,.08f,.09f), RedTail(1,0,0), GlassClear(.1f,.15f,.2f,.3f),
        GaugeFace(.05f,.05f,.06f), GoldStripe(1,.78f,0);
    Profile->Helmet=Color(2).ToFColorSRGB().ToHex(); Profile->GearStyle=Color(3).ToFColorSRGB().ToHex();
    Profile->Presets.Add(FString::FromInt(A[0]),FVector(A[4],A[5],A[6]*.01));
    bool ImportedBike=A[0]==3 && Custom->GetNumSections()>0;
    Custom->SetVisibility(ImportedBike);
    Custom->SetRelativeTransform(FTransform(FRotator(0,A[10],0),FVector(A[11],0,A[12]-55),FVector(A[9]*.01)));
    Custom->SetVectorParameterValueOnMaterials(TEXT("Color"),FVector(Color(1).R,Color(1).G,Color(1).B));
    Lamp->SetRelativeLocation(FVector(85+A[16],0,40+A[17]));
    Motor->SetRelativeLocation(FVector(-90+A[18],26,-17+A[19]));
    Profile->Sockets.Add(TEXT("Lamp"),Lamp->GetRelativeTransform());
    Profile->Sockets.Add(TEXT("Exhaust"),Motor->GetRelativeTransform());
    TArray<UStaticMeshComponent*> Parts; GetComponents(Parts);
    for(auto* M:Parts){
        if(M==Dome||M->IsA<UInstancedStaticMeshComponent>()) continue;
        FString N=M->GetName(); bool Head=N=="Helmet"||N=="Visor";
        bool RiderPart=N=="Hip"||N=="Yoke"||Head||N=="Coat"||N.EndsWith("Leg")||N.EndsWith("Arm");
        if(N.StartsWith("Alloy1_")||N.StartsWith("Alloy-1_")){FVector P=M->GetRelativeLocation();P.X=FMath::Sign(P.X)*(72+A[15]);M->SetRelativeLocation(P);}
        M->SetVisibility(RiderPart?CameraIndex>=2:!ImportedBike);
        FLinearColor C=MatteBlack; float R=0.8f, Mt=0.1f;
        if(N=="Tank"||N=="TankIndentL"||N=="TankIndentR"||N=="TankBadge"){C=TankBlack;R=0.15f;Mt=0.4f; if(N=="Tank")M->SetRelativeScale3D(A[0]==1?FVector(1.65,.59,.78):A[0]==2?FVector(.95,.46,.59):FVector(1.36,.52,.61));}
        else if(N=="FuelCap"){C=Chrome;R=0.05f;Mt=1;}
        else if(N.Contains("ForkSlider")||N.Contains("ForkLower")||N.Contains("Mirror")||N.Contains("HeadlightRim")||N.Contains("StemNut")||N.Contains("BarEnd")||N.Contains("Muffler")||N.Contains("ExhaustHeader")||N.Contains("HeatShield")||N.Contains("HandlebarRiser")||N=="Handlebar"||N=="TripleTreeTop"||N=="TripleTreeBottom"||N=="FrontDisc"||N=="RearDisc"||N.Contains("Shock")||N=="SwingarmPivot"||N=="ChainAdjusterL"||N=="ChainAdjusterR"){C=Chrome;R=0.1f;Mt=1;}
        else if(N.Contains("EngineCase")||N.Contains("Cylinder")||N.Contains("Gearbox")||N.Contains("OilCooler")||N.Contains("Pushrod")||N.Contains("Fin")||N.Contains("FootPeg")||N.Contains("BrakePedal")||N.Contains("ShiftPedal")||N=="Speedo"||N=="Tachometer"||N.Contains("MirrorStalk")){C=BrushedAlu;R=0.4f;Mt=0.8f;}
        else if(N.Contains("Frame")||N.Contains("Swingarm")||N.Contains("Fender")||N.Contains("SeatCowl")||N=="RearFender"||N=="LicensePlate"||N=="EngineMountFront"||N=="EngineMountRear"){C=MatteBlack;R=0.85f;Mt=0.1f;}
        else if(N.Contains("Tire")||N.Contains("Wheel")){C=TireBlack;R=0.9f;Mt=0;}
        else if(N=="Seat"){C=FLinearColor(.08f,.07f,.06f);R=0.7f;Mt=0;}
        else if(N=="TailLight"){C=RedTail;R=0.2f;Mt=0;}
        else if(N=="HeadlightGlass"||N.Contains("MirrorGlass")){C=GlassClear;R=0.05f;Mt=0;}
        else if(N=="HeadlightReflector"){C=FLinearColor(.9f,.9f,.85f);R=0.1f;Mt=0.9f;}
        else if(N=="Speedo"||N=="Tachometer"||N=="DigitalDisplay"){C=GaugeFace;R=0.3f;Mt=0.2f;}
        else if(N.Contains("Indicator")){C=FLinearColor(1,.5f,0);R=0.2f;Mt=0;}
        else if(N.Contains("ForkGaiter")){C=TireBlack;R=0.8f;Mt=0;}
        if(RiderPart){if(N!="Visor")C=Color(Head?2:3);FVector At=M->GetRelativeLocation();At.X=(Head?(N=="Helmet"?-2:4):N.EndsWith("Arm")?21:N.EndsWith("Leg")?-12:-17)+A[13];At.Z=(Head?(N=="Helmet"?112:114):N.EndsWith("Arm")?71:N.EndsWith("Leg")?16:69)+A[14];if(N=="Yoke"){C=Color(1);At=FVector(-21+A[13],0,79+A[14]);}if(N=="Hip")At=FVector(-22+A[13],0,43+A[14]);M->SetRelativeLocation(At);}
        if(N=="FrontWheel"||N=="FrontTire"||N=="FrontDisc"){FVector P=M->GetRelativeLocation();P.X=72+A[15];M->SetRelativeLocation(P);if(N=="FrontWheel"||N=="FrontTire")Profile->Sockets.Add(FName(*N),M->GetRelativeTransform());}
        if(N=="RearWheel"||N=="RearTire"||N=="RearDisc"){FVector P=M->GetRelativeLocation();P.X=-72-A[15];M->SetRelativeLocation(P);if(N=="RearWheel"||N=="RearTire")Profile->Sockets.Add(FName(*N),M->GetRelativeTransform());}
        if(N=="Handlebar"){M->SetRelativeLocation(FVector(55+A[15],0,53+(A[0]==1?11:0)));Profile->Sockets.Add(TEXT("Bars"),M->GetRelativeTransform());}
        if(N=="Seat"){M->SetRelativeLocation(FVector(-46+A[13],0,29+A[14]));Profile->Sockets.Add(TEXT("Seat"),M->GetRelativeTransform());}
        M->SetVectorParameterValueOnMaterials(TEXT("Color"),FVector(C.R,C.G,C.B));M->SetScalarParameterValueOnMaterials(TEXT("Roughness"),R);M->SetScalarParameterValueOnMaterials(TEXT("Metallic"),Mt);if(C.A<1)M->SetScalarParameterValueOnMaterials(TEXT("Opacity"),C.A);
    }
}

// Triangle soup already transformed from glTF scene space. Flat shading keeps
// seams intact. Reverse faces support both authoring conventions.
void ASummitBike::LoadTriangles(const TArray<float>& Data)
{
    if(Data.IsEmpty()||Data.Num()%9||Data.Num()>900000) return;
    TArray<FVector> V,Normals;
    TArray<int32> Tri;
    FBox Bounds(ForceInit);
    for(int I=0;I<Data.Num();I+=3){
        FVector Point(Data[I],Data[I+1],Data[I+2]);
        if(Point.ContainsNaN()||Point.GetAbsMax()>1e7) return;
        Bounds+=Point;
        V.Add(Point);
    }
    const double Length=Bounds.GetSize().GetMax();
    if(Length<1e-6) return;
    FVector Origin=Bounds.GetCenter();
    Origin.Z=Bounds.Min.Z;
    for(auto& Point:V) Point=(Point-Origin)*(212/Length);
    for(int I=0;I<V.Num();I+=3){
        const FVector Normal=FVector::CrossProduct(V[I+1]-V[I],V[I+2]-V[I]).GetSafeNormal();
        Normals.Append({Normal,Normal,Normal});
        Tri.Append({I,I+2,I+1,I,I+1,I+2});
    }
    Custom->CreateMeshSection(0,V,Tri,Normals,TArray<FVector2D>(),TArray<FColor>(),TArray<FProcMeshTangent>(),false);
    ApplyStyle();
}




