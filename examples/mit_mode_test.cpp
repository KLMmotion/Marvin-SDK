// MIT mode smoke test for Marvin SDK 100390001.
//
// Build from the repository root:
//   mkdir -p build
//   g++ contrlSDK100390001/*.cpp -Wall -O2 -fPIC -shared \
//       -o build/libMarvinSDK.so -lpthread -lrt -DCMPL_LIN
//   g++ -std=c++11 -DCMPL_LIN examples/mit_mode_test.cpp \
//       -IcontrlSDK100390001 -Lbuild -lMarvinSDK -Wl,-rpath,'$ORIGIN' \
//       -lpthread -lrt -o build/mit_mode_test
//
// Run:
//   ./build/mit_mode_test <robot_ip> [A|B] [duration_ms=5000] [period_ms=2]
//
// The robot.ini setting JointPIDCtlType=2 must be enabled before entering MIT
// mode. Once MIT mode is entered, commands must keep arriving at a real-time
// rate; stopping this process stops MIT command output.

#include "MarvinSDK.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace
{
constexpr int kJointCount = 7;
constexpr int kDefaultDurationMs = 5000;
constexpr int kDefaultPeriodMs = 2;
constexpr int kDefaultRunVel = 10;
constexpr int kDefaultRunAcc = 10;
constexpr int kFrameTimeoutMs = 2000;
constexpr int kSendReadyTimeoutUs = 3000;
constexpr int kModeEnterTimeoutMs = 1500;
constexpr bool kUseFeedforwardTorque = false;

std::atomic<bool> g_running(true);

void SignalHandler(int)
{
	g_running = false;
}

struct Config
{
	std::array<unsigned char, 4> ip{};
	char arm = 'A';
	int duration_ms = kDefaultDurationMs;
	int period_ms = kDefaultPeriodMs;
};

void PrintUsage(const char *program)
{
	std::cerr << "Usage: " << program
		  << " <robot_ip> [A|B] [duration_ms=5000] [period_ms=2]\n";
}

bool ParseIp(const char *text, std::array<unsigned char, 4> *ip)
{
	int a = 0;
	int b = 0;
	int c = 0;
	int d = 0;
	char tail = '\0';
	if (std::sscanf(text, "%d.%d.%d.%d%c", &a, &b, &c, &d, &tail) != 4)
	{
		return false;
	}
	const int parts[4] = {a, b, c, d};
	for (int i = 0; i < 4; ++i)
	{
		if (parts[i] < 0 || parts[i] > 255)
		{
			return false;
		}
		(*ip)[i] = static_cast<unsigned char>(parts[i]);
	}
	return true;
}

bool ParseInt(const char *text, int min_value, int max_value, int *value)
{
	char *end = nullptr;
	const long parsed = std::strtol(text, &end, 10);
	if (end == text || *end != '\0' || parsed < min_value || parsed > max_value)
	{
		return false;
	}
	*value = static_cast<int>(parsed);
	return true;
}

bool ParseArgs(int argc, char **argv, Config *config)
{
	if (argc < 2 || argc > 5)
	{
		return false;
	}
	if (!ParseIp(argv[1], &config->ip))
	{
		std::cerr << "Invalid robot IP: " << argv[1] << "\n";
		return false;
	}
	if (argc >= 3)
	{
		if (std::strlen(argv[2]) != 1 || (argv[2][0] != 'A' && argv[2][0] != 'B' &&
					     argv[2][0] != 'a' && argv[2][0] != 'b'))
		{
			std::cerr << "Invalid arm: " << argv[2] << "\n";
			return false;
		}
		config->arm = static_cast<char>(std::toupper(argv[2][0]));
	}
	if (argc >= 4 && !ParseInt(argv[3], 0, 24 * 60 * 60 * 1000, &config->duration_ms))
	{
		std::cerr << "Invalid duration_ms: " << argv[3] << "\n";
		return false;
	}
	if (argc >= 5 && !ParseInt(argv[4], 1, 5, &config->period_ms))
	{
		std::cerr << "Invalid period_ms: " << argv[4] << " (valid range: 1..5)\n";
		return false;
	}
	return true;
}

int ArmIndex(char arm)
{
	return arm == 'A' ? 0 : 1;
}

bool RequestControllerGravity(char arm)
{
	char name[30] = {0};
	if (arm == 'A')
	{
		std::strncpy(name, "CHANNEL0", sizeof(name) - 1);
		return OnSetIntPara(name, DCSS_CMD_ARM0_GET_DATA_GRAVITY) == 0;
	}
	std::strncpy(name, "CHANNEL1", sizeof(name) - 1);
	return OnSetIntPara(name, DCSS_CMD_ARM1_GET_DATA_GRAVITY) == 0;
}

bool WaitNextFrame(char arm, int timeout_ms, DCSS *frame)
{
	DCSS current{};
	if (!OnGetBuf(&current))
	{
		return false;
	}

	const int idx = ArmIndex(arm);
	const int initial_serial = current.m_Out[idx].m_OutFrameSerial;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
	while (std::chrono::steady_clock::now() < deadline)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		if (!OnGetBuf(&current))
		{
			continue;
		}
		if (current.m_Out[idx].m_OutFrameSerial != initial_serial)
		{
			*frame = current;
			return true;
		}
	}
	return false;
}

bool CopyFeedback(const DCSS &frame,
		  char arm,
		  std::array<double, kJointCount> *pos,
		  std::array<double, kJointCount> *tor)
{
	const RT_OUT &out = frame.m_Out[ArmIndex(arm)];
	for (int i = 0; i < kJointCount; ++i)
	{
		const double p = out.m_FB_Joint_Pos[i];
		const double t = kUseFeedforwardTorque ? out.m_EST_Joint_Firc_Dot[i] : 0.0;
		if (!std::isfinite(p) || (kUseFeedforwardTorque && !std::isfinite(t)))
		{
			std::cerr << "Invalid feedback at joint " << i << ": pos=" << p
				  << ", tor=" << t << "\n";
			return false;
		}
		(*pos)[i] = p;
		(*tor)[i] = t;
	}
	return true;
}

void CopyTorque(const DCSS &frame, char arm, std::array<double, kJointCount> *tor)
{
	if (!kUseFeedforwardTorque)
	{
		tor->fill(0.0);
		return;
	}

	const RT_OUT &out = frame.m_Out[ArmIndex(arm)];
	for (int i = 0; i < kJointCount; ++i)
	{
		const double value = out.m_EST_Joint_Firc_Dot[i];
		if (std::isfinite(value))
		{
			(*tor)[i] = value;
		}
	}
}

std::string ArrayToString(const std::array<double, kJointCount> &values)
{
	std::ostringstream os;
	os << std::fixed << std::setprecision(6) << "[";
	for (int i = 0; i < kJointCount; ++i)
	{
		if (i > 0)
		{
			os << ", ";
		}
		os << values[i];
	}
	os << "]";
	return os.str();
}

void PrintArmStatus(const char *prefix, char arm, const DCSS &frame)
{
	const int idx = ArmIndex(arm);
	std::cout << prefix << ": arm=" << arm
		  << " cur_state=" << frame.m_State[idx].m_CurState
		  << " cmd_state=" << frame.m_State[idx].m_CmdState
		  << " err=" << frame.m_State[idx].m_ERRCode
		  << " imp_type=" << frame.m_In[idx].m_ImpType
		  << " low_spd=" << static_cast<int>(frame.m_Out[idx].m_LowSpdFlag)
		  << " serial=" << frame.m_Out[idx].m_OutFrameSerial << "\n";
}

bool IsMitJointMode(char arm, const DCSS &frame)
{
	const int idx = ArmIndex(arm);
	return frame.m_State[idx].m_CurState == ARM_STATE_TORQ &&
	       frame.m_In[idx].m_ImpType == ARM_IMP_JOINT;
}

bool CheckFeedbackFinite(char arm, const DCSS &frame)
{
	const RT_OUT &out = frame.m_Out[ArmIndex(arm)];
	for (int i = 0; i < kJointCount; ++i)
	{
		if (!std::isfinite(static_cast<double>(out.m_FB_Joint_Pos[i])) ||
		    !std::isfinite(static_cast<double>(out.m_FB_Joint_Vel[i])) ||
		    !std::isfinite(static_cast<double>(out.m_FB_Joint_SToq[i])))
		{
			std::cerr << "Invalid servo feedback at joint " << i << "\n";
			return false;
		}
	}
	return true;
}

bool ClearErrorsAndCheckServo(char arm)
{
	std::cout << "Clearing errors for arm " << arm << "\n";
	if (arm == 'A')
	{
		OnClearErr_A();
	}
	else
	{
		OnClearErr_B();
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(200));

	long servo_err[kJointCount] = {0};
	if (arm == 'A')
	{
		OnGetServoErr_A(servo_err);
	}
	else
	{
		OnGetServoErr_B(servo_err);
	}

	bool servo_ok = true;
	for (int i = 0; i < kJointCount; ++i)
	{
		if (servo_err[i] != 0)
		{
			std::cerr << "Servo error remains: joint " << i << " err=" << servo_err[i] << "\n";
			servo_ok = false;
		}
	}
	if (!servo_ok)
	{
		return false;
	}

	DCSS frame{};
	if (!WaitNextFrame(arm, kFrameTimeoutMs, &frame))
	{
		std::cerr << "No servo feedback frame after clearing errors\n";
		return false;
	}
	PrintArmStatus("Servo feedback", arm, frame);

	const int idx = ArmIndex(arm);
	if (frame.m_State[idx].m_CurState == ARM_STATE_ERROR || frame.m_State[idx].m_ERRCode != 0)
	{
		std::cerr << "Arm state still has error after clearing\n";
		return false;
	}
	if (frame.m_Out[idx].m_LowSpdFlag != 1)
	{
		std::cerr << "Arm is not stationary; refusing to enter MIT mode\n";
		return false;
	}
	return CheckFeedbackFinite(arm, frame);
}

bool AppendArmSetupCommands(char arm,
			    const std::array<double, kJointCount> &kp,
			    const std::array<double, kJointCount> &kd,
			    bool include_mode_switch)
{
	if (arm == 'A')
	{
		if (!OnSetJointLmt_A(kDefaultRunVel, kDefaultRunAcc) ||
		    !OnSetJointKD_A(const_cast<double *>(kp.data()), const_cast<double *>(kd.data())))
		{
			return false;
		}
		return !include_mode_switch ||
		       (OnSetTargetState_A(ARM_STATE_TORQ) && OnSetImpType_A(ARM_IMP_JOINT));
	}

	if (!OnSetJointLmt_B(kDefaultRunVel, kDefaultRunAcc) ||
	    !OnSetJointKD_B(const_cast<double *>(kp.data()), const_cast<double *>(kd.data())))
	{
		return false;
	}
	return !include_mode_switch ||
	       (OnSetTargetState_B(ARM_STATE_TORQ) && OnSetImpType_B(ARM_IMP_JOINT));
}

bool ClearSetWhenReady(int timeout_us)
{
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(timeout_us);
	do
	{
		if (OnClearSet())
		{
			return true;
		}
		std::this_thread::sleep_for(std::chrono::microseconds(100));
	} while (std::chrono::steady_clock::now() < deadline);

	return OnClearSet();
}

bool SetArmMode0(char arm)
{
	std::cout << "Switching arm " << arm << " to mode 0\n";
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
	bool command_sent = false;

	do
	{
		if (!ClearSetWhenReady(kSendReadyTimeoutUs))
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			continue;
		}

		const bool mode_ok = (arm == 'A') ? OnSetTargetState_A(ARM_STATE_IDLE)
					       : OnSetTargetState_B(ARM_STATE_IDLE);
		if (mode_ok && OnSetSend())
		{
			command_sent = true;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	} while (std::chrono::steady_clock::now() < deadline);

	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	DCSS frame{};
	if (OnGetBuf(&frame))
	{
		PrintArmStatus("Exit mode command sent", arm, frame);
	}
	if (!command_sent)
	{
		std::cerr << "Failed to send mode 0 command before release\n";
	}
	return command_sent;
}

bool SendMitCommand(char arm,
		    const std::array<double, kJointCount> &kp,
		    const std::array<double, kJointCount> &kd,
		    const std::array<double, kJointCount> &pos,
		    const std::array<double, kJointCount> &vel,
		    const std::array<double, kJointCount> &tor)
{
	if (!ClearSetWhenReady(kSendReadyTimeoutUs))
	{
		std::cerr << "OnClearSet failed: SDK send buffer is still busy\n";
		return false;
	}
	if (!FX_MITControl(arm,
			   const_cast<double *>(kp.data()),
			   const_cast<double *>(kd.data()),
			   const_cast<double *>(pos.data()),
			   const_cast<double *>(vel.data()),
			   const_cast<double *>(tor.data())))
	{
		std::cerr << "FX_MITControl failed\n";
		return false;
	}
	if (!OnSetSend())
	{
		std::cerr << "OnSetSend failed\n";
		return false;
	}
	return true;
}

bool EnterMitMode(char arm,
		  const std::array<double, kJointCount> &kp,
		  const std::array<double, kJointCount> &kd,
		  const std::array<double, kJointCount> &pos,
		  const std::array<double, kJointCount> &vel,
		  const std::array<double, kJointCount> &tor,
		  int period_ms)
{
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kModeEnterTimeoutMs);
	auto next_tick = std::chrono::steady_clock::now();
	int attempts = 0;
	DCSS frame{};

	while (std::chrono::steady_clock::now() < deadline)
	{
		if (!ClearSetWhenReady(kSendReadyTimeoutUs))
		{
			std::cerr << "OnClearSet failed while entering MIT mode\n";
			return false;
		}
		if (!AppendArmSetupCommands(arm, kp, kd, true))
		{
			std::cerr << "Failed to append MIT mode commands\n";
			return false;
		}
		if (!FX_MITControl(arm,
				   const_cast<double *>(kp.data()),
				   const_cast<double *>(kd.data()),
				   const_cast<double *>(pos.data()),
				   const_cast<double *>(vel.data()),
				   const_cast<double *>(tor.data())))
		{
			std::cerr << "FX_MITControl failed while entering MIT mode\n";
			return false;
		}
		if (!OnSetSend())
		{
			std::cerr << "OnSetSend failed while entering MIT mode\n";
			return false;
		}

		++attempts;
		if (OnGetBuf(&frame) && IsMitJointMode(arm, frame))
		{
			PrintArmStatus("MIT mode confirmed", arm, frame);
			ClearSetWhenReady(kSendReadyTimeoutUs);
			return true;
		}

		if (attempts == 1 || attempts % 50 == 0)
		{
			if (OnGetBuf(&frame))
			{
				PrintArmStatus("Waiting for MIT mode", arm, frame);
			}
		}

		next_tick += std::chrono::milliseconds(period_ms);
		std::this_thread::sleep_until(next_tick);
		if (std::chrono::steady_clock::now() > next_tick + std::chrono::milliseconds(period_ms))
		{
			next_tick = std::chrono::steady_clock::now();
		}
	}

	if (OnGetBuf(&frame))
	{
		PrintArmStatus("MIT mode enter timeout", arm, frame);
	}
	return false;
}

} // namespace

int main(int argc, char **argv)
{
	std::signal(SIGINT, SignalHandler);
	std::signal(SIGTERM, SignalHandler);

	Config config;
	if (!ParseArgs(argc, argv, &config))
	{
		PrintUsage(argv[0]);
		return 2;
	}

	const std::array<double, kJointCount> kp = {{6.0, 6.0, 6.0, 5.0, 3.0, 2.0, 2.0}};
	const std::array<double, kJointCount> kd = {{0.5, 0.5, 0.5, 0.5, 0.5, 0.2, 0.2}};
	const std::array<double, kJointCount> zero_vel = {{0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}};
	std::array<double, kJointCount> target_pos{};
	std::array<double, kJointCount> feedforward_tor{};

	if (!OnLinkTo(config.ip[0], config.ip[1], config.ip[2], config.ip[3]))
	{
		std::cerr << "OnLinkTo failed\n";
		return 1;
	}

	if (!ClearErrorsAndCheckServo(config.arm))
	{
		std::cerr << "Servo check failed\n";
		SetArmMode0(config.arm);
		OnRelease();
		return 1;
	}

	if (kUseFeedforwardTorque)
	{
		std::cout << "Requesting controller gravity data for arm " << config.arm << "\n";
		if (!RequestControllerGravity(config.arm))
		{
			std::cerr << "Failed to request controller gravity data\n";
			SetArmMode0(config.arm);
			OnRelease();
			return 1;
		}
	}
	else
	{
		std::cout << "Feedforward torque disabled; using zero torque command\n";
	}

	std::cout << "Waiting for first feedback frame\n";
	DCSS first_frame{};
	if (!WaitNextFrame(config.arm, kFrameTimeoutMs, &first_frame) ||
	    !CopyFeedback(first_frame, config.arm, &target_pos, &feedforward_tor))
	{
		std::cerr << "Failed to read the first valid feedback frame\n";
		SetArmMode0(config.arm);
		OnRelease();
		return 1;
	}

	std::cout << "Arm " << config.arm << " target pos: " << ArrayToString(target_pos) << "\n";
	std::cout << "MIT torque command: " << ArrayToString(feedforward_tor) << "\n";

	std::cout << "Entering MIT mode\n";
	if (!EnterMitMode(config.arm, kp, kd, target_pos, zero_vel, feedforward_tor, config.period_ms))
	{
		std::cerr << "Failed to enter MIT mode\n";
		SetArmMode0(config.arm);
		OnRelease();
		return 1;
	}

	std::cout << "MIT loop started: period=" << config.period_ms
		  << " ms, duration=" << config.duration_ms
		  << " ms. Press Ctrl+C to stop.\n";

	const auto start = std::chrono::steady_clock::now();
	auto next_tick = start;
	long cycles = 0;
	while (g_running)
	{
		if (config.duration_ms > 0)
		{
			const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
						    std::chrono::steady_clock::now() - start)
						    .count();
			if (elapsed_ms >= config.duration_ms)
			{
				break;
			}
		}

		DCSS frame{};
		if (OnGetBuf(&frame))
		{
			CopyTorque(frame, config.arm, &feedforward_tor);
		}

		if (!SendMitCommand(config.arm, kp, kd, target_pos, zero_vel, feedforward_tor))
		{
			std::cerr << "Failed to send MIT command at cycle " << cycles << "\n";
			SetArmMode0(config.arm);
			OnRelease();
			return 1;
		}

		++cycles;
		next_tick += std::chrono::milliseconds(config.period_ms);
		std::this_thread::sleep_until(next_tick);
		if (std::chrono::steady_clock::now() > next_tick + std::chrono::milliseconds(config.period_ms))
		{
			next_tick = std::chrono::steady_clock::now();
		}
	}

	std::cout << "MIT loop stopped after " << cycles << " cycles\n";
	SetArmMode0(config.arm);
	OnRelease();
	return 0;
}
