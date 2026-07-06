// Simple MIT mode interface test.
//
// Build:
//   mkdir -p build
//   g++ contrlSDK100390001/*.cpp -Wall -O2 -fPIC -shared \
//       -o build/libMarvinSDK.so -lpthread -lrt -DCMPL_LIN
//   g++ -std=c++11 -DCMPL_LIN examples/mit_mode_test.cpp \
//       -IcontrlSDK100390001 -Lbuild -lMarvinSDK -Wl,-rpath,'$ORIGIN' \
//       -lpthread -lrt -o build/mit_mode_test
//
// Run:
//   ./build/mit_mode_test <robot_ip> [A|B] [duration_ms=5000] [period_ms=2]

#include "MarvinSDK.h"

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>

static volatile bool g_running = true;

static void OnSignal(int)
{
	g_running = false;
}

static bool ParseIp(const char *text, unsigned char ip[4])
{
	int a = 0;
	int b = 0;
	int c = 0;
	int d = 0;
	char tail = 0;
	if (std::sscanf(text, "%d.%d.%d.%d%c", &a, &b, &c, &d, &tail) != 4)
	{
		return false;
	}
	if (a < 0 || a > 255 || b < 0 || b > 255 || c < 0 || c > 255 || d < 0 || d > 255)
	{
		return false;
	}
	ip[0] = static_cast<unsigned char>(a);
	ip[1] = static_cast<unsigned char>(b);
	ip[2] = static_cast<unsigned char>(c);
	ip[3] = static_cast<unsigned char>(d);
	return true;
}

static void Print7(const char *name, const double v[7])
{
	std::cout << name << "=[";
	for (int i = 0; i < 7; ++i)
	{
		if (i > 0)
		{
			std::cout << ", ";
		}
		std::cout << v[i];
	}
	std::cout << "]\n";
}

static bool ClearSetReady()
{
	for (int i = 0; i < 30; ++i)
	{
		if (OnClearSet())
		{
			return true;
		}
		std::this_thread::sleep_for(std::chrono::microseconds(100));
	}
	return false;
}

static bool SendMode0(char arm)
{
	if (!ClearSetReady())
	{
		return false;
	}
	const bool ok = (arm == 'A') ? OnSetTargetState_A(ARM_STATE_IDLE)
				     : OnSetTargetState_B(ARM_STATE_IDLE);
	if (!ok)
	{
		return false;
	}
	const bool sent = OnSetSend();
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	return sent;
}

int main(int argc, char **argv)
{
	std::signal(SIGINT, OnSignal);
	std::signal(SIGTERM, OnSignal);

	if (argc < 2 || argc > 5)
	{
		std::cerr << "Usage: " << argv[0] << " <robot_ip> [A|B] [duration_ms=5000] [period_ms=2]\n";
		return 2;
	}

	unsigned char ip[4] = {0, 0, 0, 0};
	if (!ParseIp(argv[1], ip))
	{
		std::cerr << "Invalid robot IP\n";
		return 2;
	}

	char arm = 'A';
	if (argc >= 3)
	{
		arm = argv[2][0];
		if (arm == 'a')
		{
			arm = 'A';
		}
		if (arm == 'b')
		{
			arm = 'B';
		}
		if (arm != 'A' && arm != 'B')
		{
			std::cerr << "Invalid arm, use A or B\n";
			return 2;
		}
	}

	int duration_ms = (argc >= 4) ? std::atoi(argv[3]) : 5000;
	int period_ms = (argc >= 5) ? std::atoi(argv[4]) : 2;
	if (duration_ms < 0)
	{
		duration_ms = 0;
	}
	if (period_ms < 1)
	{
		period_ms = 1;
	}
	if (period_ms > 5)
	{
		period_ms = 5;
	}

	double kp[7] = {6.0, 6.0, 6.0, 5.0, 3.0, 2.0, 2.0};
	double kd[7] = {0.5, 0.5, 0.5, 0.5, 0.5, 0.2, 0.2};
	double pos[7] = {0.0};
	double vel[7] = {0.0};
	double tor[7] = {0.0}; // feedforward torque disabled

	if (!OnLinkTo(ip[0], ip[1], ip[2], ip[3]))
	{
		std::cerr << "OnLinkTo failed\n";
		return 1;
	}

	std::cout << "Set user specific data for A and B gravity torque\n";
	OnSetUserSpcfData_A(DCSS_CMD_ARM0_GET_DATA_GRAVITY);
	OnSetUserSpcfData_B(DCSS_CMD_ARM1_GET_DATA_GRAVITY);

	std::cout << "Clear error and read servo error\n";
	if (arm == 'A')
	{
		OnClearErr_A();
	}
	else
	{
		OnClearErr_B();
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(200));

	long servo_err[7] = {0};
	if (arm == 'A')
	{
		OnGetServoErr_A(servo_err);
	}
	else
	{
		OnGetServoErr_B(servo_err);
	}
	for (int i = 0; i < 7; ++i)
	{
		if (servo_err[i] != 0)
		{
			std::cerr << "Servo error joint " << i << ": " << servo_err[i] << "\n";
			SendMode0(arm);
			OnRelease();
			return 1;
		}
	}

	DCSS dcss;
	memset(&dcss, 0, sizeof(dcss));
	const int arm_index = (arm == 'A') ? 0 : 1;
	int first_serial = -1;
	for (int i = 0; i < 2000; ++i)
	{
		OnGetBuf(&dcss);
		if (dcss.m_Out[arm_index].m_OutFrameSerial != first_serial)
		{
			first_serial = dcss.m_Out[arm_index].m_OutFrameSerial;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}

	for (int i = 0; i < 7; ++i)
	{
		pos[i] = dcss.m_Out[arm_index].m_FB_Joint_Pos[i];
	}

	std::cout << "cur_state=" << dcss.m_State[arm_index].m_CurState
		  << " err=" << dcss.m_State[arm_index].m_ERRCode
		  << " low_spd=" << static_cast<int>(dcss.m_Out[arm_index].m_LowSpdFlag) << "\n";
	Print7("pos target", pos);
	Print7("tor cmd", tor);

	if (dcss.m_State[arm_index].m_ERRCode != 0 || dcss.m_State[arm_index].m_CurState == ARM_STATE_ERROR)
	{
		std::cerr << "Arm has error state\n";
		SendMode0(arm);
		OnRelease();
		return 1;
	}

	std::cout << "Enter MIT mode\n";
	if (!ClearSetReady())
	{
		std::cerr << "OnClearSet failed before MIT enter\n";
		SendMode0(arm);
		OnRelease();
		return 1;
	}
	if (arm == 'A')
	{
		OnSetJointLmt_A(10, 10);
		OnSetJointKD_A(kp, kd);
		OnSetTargetState_A(ARM_STATE_TORQ);
		OnSetImpType_A(ARM_IMP_JOINT);
	}
	else
	{
		OnSetJointLmt_B(10, 10);
		OnSetJointKD_B(kp, kd);
		OnSetTargetState_B(ARM_STATE_TORQ);
		OnSetImpType_B(ARM_IMP_JOINT);
	}
	FX_MITControl(arm, kp, kd, pos, vel, tor);
	if (!OnSetSend())
	{
		std::cerr << "OnSetSend failed while entering MIT\n";
		SendMode0(arm);
		OnRelease();
		return 1;
	}

	const auto start = std::chrono::steady_clock::now();
	auto next_tick = start;
	long cycles = 0;
	while (g_running)
	{
		if (duration_ms > 0)
		{
			const long elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
						std::chrono::steady_clock::now() - start)
						.count();
			if (elapsed_ms >= duration_ms)
			{
				break;
			}
		}

		OnGetBuf(&dcss);
		double ff_tor[7] = {0.0};
		for (int i = 0; i < 7; ++i)
		{
			ff_tor[i] = dcss.m_Out[arm_index].m_EST_Joint_Firc_Dot[i];
		}
		if (cycles % 100 == 0)
		{
			Print7("dcss ff torque", ff_tor);
		}

		if (!ClearSetReady())
		{
			std::cerr << "OnClearSet failed at cycle " << cycles << "\n";
			break;
		}
		FX_MITControl(arm, kp, kd, pos, vel, tor);
		if (!OnSetSend())
		{
			std::cerr << "OnSetSend failed at cycle " << cycles << "\n";
			break;
		}

		++cycles;
		next_tick += std::chrono::milliseconds(period_ms);
		std::this_thread::sleep_until(next_tick);
	}

	std::cout << "MIT loop stopped after " << cycles << " cycles\n";
	SendMode0(arm);
	OnRelease();
	return 0;
}
