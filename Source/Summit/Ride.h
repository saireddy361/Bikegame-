#pragma once
#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/HUD.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/SaveGame.h"
#include "Components/ActorComponent.h"
#include "ControlRigComponent.h"
#include "Ride.generated.h"

UCLASS()
class SUMMIT_API USummitProfile : public USaveGame
{
    GENERATED_BODY()
public:
    UPROPERTY(BlueprintReadWrite) FString Rider = TEXT("Rider");
    UPROPERTY(BlueprintReadWrite) FString Helmet;
    UPROPERTY(BlueprintReadWrite) FString GearStyle;
    UPROPERTY(BlueprintReadWrite) TArray<FString> Routes;
    UPROPERTY(BlueprintReadWrite) TMap<FString,FVector> Presets;
    UPROPERTY(BlueprintReadWrite) TMap<FName,FTransform> Sockets;
    UPROPERTY(BlueprintReadWrite) float Km = 0;
    UPROPERTY(BlueprintReadWrite) int32 Mode = 0;
    UPROPERTY(BlueprintReadWrite) bool Manual = false;
    UPROPERTY(BlueprintReadWrite) float Sensitivity = 2;
    UPROPERTY(BlueprintReadWrite) float DeadZone = .05f;
    UPROPERTY(BlueprintReadWrite) float MaxKph = 180;
    UPROPERTY(BlueprintReadWrite) float TorqueNm = 85;
    UPROPERTY(BlueprintReadWrite) float Handling = 1;
    UPROPERTY() TArray<int32> Setup;
};

UCLASS(BlueprintType,ClassGroup=Movement,meta=(BlueprintSpawnableComponent))
class SUMMIT_API URideDynamics : public UActorComponent
{
    GENERATED_BODY()
public:
    // Core dynamics outputs
    UPROPERTY(BlueprintReadOnly) float Speed = 0;
    UPROPERTY(BlueprintReadOnly) float RPM = 1200;
    UPROPERTY(BlueprintReadOnly) int32 Gear = 1;
    UPROPERTY(BlueprintReadOnly) float Lean = 0;
    
    // Wheel state
    UPROPERTY(BlueprintReadOnly) float FrontWheelSpin = 0;
    UPROPERTY(BlueprintReadOnly) float RearWheelSpin = 0;
    UPROPERTY(BlueprintReadOnly) float FrontSlip = 0;
    UPROPERTY(BlueprintReadOnly) float RearSlip = 0;
    UPROPERTY(BlueprintReadOnly) float FrontLoad = 0;
    UPROPERTY(BlueprintReadOnly) float RearLoad = 0;
    
    // Suspension
    UPROPERTY(BlueprintReadOnly) float FrontTravel = 0;
    UPROPERTY(BlueprintReadOnly) float RearTravel = 0;
    UPROPERTY(BlueprintReadOnly) float FrontVelocity = 0;
    UPROPERTY(BlueprintReadOnly) float RearVelocity = 0;
    
    // Chassis state
    float Spin=0,Turn=0,Accel=0;
    float Front=0,Rear=0,Vf=0,Vr=0,RollRate=0,Heading=0;
    
    // Configuration - exposed for tuning
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Drivetrain")
    float GearRatio1 = 12.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Drivetrain")
    float GearRatio2 = 9.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Drivetrain")
    float GearRatio3 = 7.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Drivetrain")
    float GearRatio4 = 5.8f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Drivetrain")
    float GearRatio5 = 4.9f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Drivetrain")
    float GearRatio6 = 4.2f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Drivetrain")
    float FinalDriveRatio = 2.5f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Wheels")
    float WheelRadius = 0.34f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Wheels")
    float WheelBase = 1.44f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Wheels")
    float FrontWeightBias = 0.49f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Brakes")
    float BrakeForceFront = 9.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Brakes")
    float BrakeForceRear = 4.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Brakes")
    float BrakeBias = 0.7f; // Front bias
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Brakes")
    bool bEnableABS = true;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Brakes")
    float ABSThreshold = 0.15f; // Slip ratio threshold
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Tires")
    float DryGrip = 1.05f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Tires")
    float WetGripReduction = 0.31f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Tires")
    float DirtGrip = 0.48f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Suspension")
    float SpringRate = 24000.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Suspension")
    float DamperRateCompression = 1750.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Suspension")
    float DamperRateRebound = 2300.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Suspension")
    float SuspensionTravelMax = 0.085f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Suspension")
    float SuspensionTravelMin = -0.055f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Steering")
    float SteeringGain = 0.86f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Steering")
    float SteeringSpeedFactor = 10.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Steering")
    float CounterSteerGain = 0.045f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Steering")
    float LowSpeedSteerGain = 0.18f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Stability")
    float LeanRateGain = 48.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Stability")
    float LeanRateDamping = 11.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Stability")
    float MaxLeanAngle = 1.0f; // ~57 deg
    
    // Crash/balance
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Stability")
    float LowSpeedBalanceThreshold = 2.0f; // m/s
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Stability")
    float BalanceTorque = 500.0f;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Stability")
    bool bEnableCrashDetection = true;
    
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Stability")
    float CrashLeanThreshold = 1.3f; // ~75 deg
    
    // Internal state
    float RearWheelSpeed = 0;
    float FrontWheelSpeed = 0;
    bool bIsCrashed = false;
    float CrashTime = 0;
    
    void Step(float Dt,float Gas,float Brake,float Steer,USummitProfile* Settings,FVector& Pos);
    
    // Helper functions
    float CalculateSlipRatio(float WheelSpeed, float VehicleSpeed, bool bIsRear);
    float CalculateLateralForce(float SlipAngle, float Load, float Grip);
    void ApplyABS(float& BrakeForce, float SlipRatio, bool bIsFront);
    bool CheckCrash(float LeanAngle, float InSpeed);
    void ResetCrash();
};

UCLASS()
class SUMMIT_API ASummitBike : public APawn
{
    GENERATED_BODY()
public:
    ASummitBike();
    virtual void BeginPlay() override;
    virtual void Tick(float Dt) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    UFUNCTION(BlueprintCallable) bool Save();
    UFUNCTION(BlueprintCallable) void NextView();
    UFUNCTION(BlueprintCallable) void Pick(int32 Kind);
    UFUNCTION(BlueprintCallable) void Media(int32 Command);
    UFUNCTION(BlueprintImplementableEvent) void Imported(int32 Kind,const FString& Path);
    UPROPERTY(BlueprintReadOnly) TObjectPtr<USummitProfile> Profile;
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly) TObjectPtr<URideDynamics> Drive;
    UPROPERTY(VisibleAnywhere) TObjectPtr<class UCameraComponent> View;
    UPROPERTY(VisibleAnywhere) TObjectPtr<class UAudioComponent> Motor;
    UPROPERTY() TObjectPtr<class USoundWaveProcedural> Synth;
    float Phase=0,LastGas=0,Pop=0,FilteredRPM=1200;
    FRandomStream Noise{173};
    TArray<float> Echo;
    int32 Cursor=0;
    void RenderMotor();
    UPROPERTY(VisibleAnywhere) TObjectPtr<class USpotLightComponent> Lamp;
    UPROPERTY() TObjectPtr<class ADirectionalLight> Sun;
    UPROPERTY() TArray<TObjectPtr<class UInstancedStaticMeshComponent>> Tiles;
    UPROPERTY() TArray<TObjectPtr<class UProceduralMeshComponent>> Roads;
    UPROPERTY() TObjectPtr<class UStaticMeshComponent> Dome;
    UPROPERTY() TObjectPtr<class UMaterialInstanceDynamic> SkyFinish;
    UPROPERTY() TObjectPtr<class UMaterialInstanceDynamic> SeaFinish;
    UPROPERTY() TObjectPtr<class UMaterialInstanceDynamic> BrakeFinish;
    UPROPERTY() TObjectPtr<class UExponentialHeightFogComponent> Mist;
    UPROPERTY() TObjectPtr<class USkyLightComponent> Ambient;
    TMap<FString,UStaticMeshComponent*> PiecesByName;
    float Bank=0,VisualBank=0;
    void Pose(float Dt);
    FVector CameraPos=FVector::ZeroVector;
    int32 PriorView=-1;
    void SetupScenery();
    void UpdateView(float Dt,float Pitch,float Yaw,float Roll);
    UPROPERTY() TObjectPtr<class UTexture2D> Cockpit;
    TArray<uint8> ExhaustPCM;
    float LoopPos=0,LoadLevel=0;
    void LoadCockpit();
    int32 CameraIndex=0,Tile=-999;
    float Gas=0,Brake=0,Steer=0,Time=0,NextSave=30,Accumulator=0;
    bool High=false,Down[10]={};
    FVector Position=FVector::ZeroVector;
    void ReadControls();
    UPROPERTY() TObjectPtr<class UProceduralMeshComponent> Custom;
    
    // Rider system
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Rider")
    TObjectPtr<class USkeletalMeshComponent> RiderMesh;
    
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Rider")
    TObjectPtr<class UControlRigComponent> RiderControlRig;
    
    // IK Targets (updated each frame)
    UPROPERTY(Transient)
    FTransform LeftHandTarget;
    
    UPROPERTY(Transient)
    FTransform RightHandTarget;
    
    UPROPERTY(Transient)
    FTransform LeftFootTarget;
    
    UPROPERTY(Transient)
    FTransform RightFootTarget;
    
    UPROPERTY(Transient)
    FTransform HipTarget;
    
    // Rider animation state
    UPROPERTY(Transient)
    float RiderLean = 0;
    
    UPROPERTY(Transient)
    float RiderTuck = 0;
    
    UPROPERTY(Transient)
    float RiderHeadLook = 0;
    
    FString Track;
    float NextMix=0;
    bool InMenu=false;
    void ApplyStyle();
    void LoadTriangles(const TArray<float>& Data);
    void LandscapeTile(int32 Index);
    
    // Rider IK functions
    void UpdateRiderIK(float Dt);
    void SetupRider();
    void UpdateRiderAnimation(float Dt);
    
    // Post-process setup
    void SetupNightPostProcess();
};

UCLASS()
class SUMMIT_API ASummitHUD : public AHUD
{
    GENERATED_BODY()
public:
    virtual void DrawHUD() override;
    void DrawCockpitCluster(class ASummitBike* Bike, float W, float H, float K);
    void DrawCircleHUD(float X, float Y, float Radius, int32 NumSides, const FLinearColor& Color);
};

UCLASS()
class SUMMIT_API ASummitMode : public AGameModeBase
{
    GENERATED_BODY()
public:
    ASummitMode();
};
