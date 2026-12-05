// One run of IOH_Debug's emulator benchmark. IOH_Debug.c includes this twice, after EmuBench.h,
// each time in a namespace of its own: once with the emulator in flash, once in ITCM.

// The DWT counter widened to 64 bits, kept on the heap with the rest of the run; EmuBenchRun
// asks for it every slice, well inside a wrap
CPU6502_INLINE uint64_t EmuBenchNowNs(void)
{
   uint32_t Now = ARM_DWT_CYCCNT;
   EmuBenchC64.ClockTicks += (uint32_t)(Now - EmuBenchC64.ClockLast);
   EmuBenchC64.ClockLast = Now;
   return EmuBenchC64.ClockTicks * 1000 / (F_CPU_ACTUAL / 1000000);
}

// The speeds are of the emulation alone: the time in the hooks comes off first
static FLASHMEM void FTBenchReport(const EmuBenchResult *R, uint64_t HookTicks, struct FTBench *Out)
{
   Out->Status = R->Status == EmuBench_Done ? FTBench_Done : R->Status == EmuBench_TimeLimit ? FTBench_TimeLimit : FTBench_Stopped;
   Out->StopPc = R->StopPc;
   uint64_t Ns = R->RunNs ? R->RunNs : 1;
   uint64_t HookNs = HookTicks * 1000 / (F_CPU_ACTUAL / 1000000);
   uint64_t EmuNs = Ns > HookNs ? Ns - HookNs : 1;
   uint64_t Ms = Ns / 1000000, HookMs = HookNs / 1000000;
   Out->ElapsedmS = Ms > 0xffff ? 0xffff : Ms;
   Out->HookmS = HookMs > 0xffff ? 0xffff : HookMs;
   uint64_t Speed = R->CpuCycles * 100000 / EmuNs, Mips = R->Instructions * 100000 / EmuNs;
   Out->Speed = Speed / 100;
   Out->SpeedHundredths = Speed % 100;
   Out->Mips = Mips / 100;
   Out->MipsHundredths = Mips % 100;
   Out->HookCalls = R->HookCalls > 0xffff ? 0xffff : R->HookCalls;
   uint64_t PerCall = R->HookCalls ? HookNs / R->HookCalls : 0;
   Out->HookNs = PerCall > 0xffff ? 0xffff : PerCall;
   Out->Bitmap = R->Bitmap;
}

// noinline keeps the run, and what inlines into it, where EMU_BENCH_FN puts it
static EMU_BENCH_FN __attribute__((noinline)) void FTBenchRun(const uint8_t *Roms, bool Hooks, void (*Live)(uint16_t, uint8_t),
                                                             struct FTBench *Out)
{
   BasicEmuHeap = (BasicEmuState *)malloc(sizeof(BasicEmuState));
   EmuBenchHeap = (EmuBenchState *)malloc(sizeof(EmuBenchState));
   if (!BasicEmuHeap || !EmuBenchHeap) Out->Status = FTBench_NoMemory;
   else
   {
      BasicEmuInit(NULL, Roms, Roms + 0x2000, NULL, Hooks ? (1u << BasicEmuHook_Count) - 1 : 0);
      EmuBenchOptions Opt = { .Speed = 1, .MaxC64Cycles = 1e12, .MaxNs = FTBenchMaxNs, .Live = Live };
      EmuBenchResult R;
      EmuBenchRun(SinePlotPrg, sizeof SinePlotPrg, &Opt, &R);
      FTBenchReport(&R, BasicEmu.HookTicks, Out);
   }
   free(BasicEmuHeap);
   free(EmuBenchHeap);
   BasicEmuHeap = NULL;
   EmuBenchHeap = NULL;
}

// IOH_TeensyCPU's run: the C64's own program, caught at RUN by TeensyCPU's wedge, run here until
// the 6510 must take over. false when there was no memory for it, and nothing ran.
static EMU_BENCH_FN __attribute__((noinline, unused)) bool TCpuRun(const uint8_t *Roms, double RealHz,
                                                                       const EmuBenchOptions *Bus, struct TCpuResult *Out)
{
   BasicEmuHeap = (BasicEmuState *)malloc(sizeof(BasicEmuState));
   EmuBenchHeap = (EmuBenchState *)malloc(sizeof(EmuBenchState));
   bool Ran = BasicEmuHeap && EmuBenchHeap;
   if (Ran)
   {
      BasicEmuInit(NULL, Roms, Roms + 0x2000, NULL, (1u << BasicEmuHook_Count) - 1);
      BasicEmuSetLazy();
      Cpu6502 Cpu;
      memset(&Cpu, 0, sizeof Cpu);
      EmuBenchOptions Opt = *Bus;
      Opt.RealHz = RealHz;
      Opt.MaxNs = TCpuMaxNs;
      EmuBenchResult R;
      EmuBenchResume(&Cpu, &Opt, &R);
      // The border says how far a run that never gives the C64 back got: green, yellow or red
      // for the run's end (READY, the time limit, an instruction the 6510 runs), then the
      // program's own color once the hand-back is written.
      Bus->Live(0xd020, R.Status == EmuBench_Done ? 5 : R.Status == EmuBench_TimeLimit ? 7 : 2);
      EmuBenchHandBack(&Cpu);
      BasicEmuFlushAll();
      Bus->Live(0xd020, EmuBenchC64.Io[0x020]);
      uint64_t Ms = R.RunNs / 1000000;
      Out->ElapsedmS = Ms > 0xffff ? 0xffff : Ms;
      Out->Fetched = BasicEmu.Fetched;
   }
   free(BasicEmuHeap);
   free(EmuBenchHeap);
   BasicEmuHeap = NULL;
   EmuBenchHeap = NULL;
   return Ran;
}
