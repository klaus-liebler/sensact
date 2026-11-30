// SPDX-License-Identifier: MIT
//
// NXP PCA9555 16-bit I2C I/O expander as an I2C device for Renode, compiled at run time by
// sensacths08.resc:
//   in0: Miscellaneous.PCA9555 @ i2c3 0x20
//
// Modelled: the eight registers (0/1 Input Port, 2/3 Output Port, 4/5 Polarity Inversion, 6/7
// Configuration) with their power-on values (outputs 0xFF, no inversion, all pins inputs); the first
// byte of a write is the command (register pointer), every further byte goes to the register and
// moves the pointer to the other register of its pair (0 <-> 1, 2 <-> 3, ...) - reads likewise. An
// input pin reads its level XOR its polarity bit; an output pin reads the output register. The pins
// are high until pulled low (the pull-ups of the button boards): Press(n) pulls pin n (0..15:
// IO0_0..IO0_7, IO1_0..IO1_7) to GND, Release(n) lets it go - from the monitor:
//   sysbus.i2c3.in1 Press 1
// The INT output is not modelled.
using System;
using Antmicro.Renode.Peripherals.I2C;

namespace Antmicro.Renode.Peripherals.Miscellaneous
{
    public class PCA9555 : II2CPeripheral
    {
        public PCA9555()
        {
            Reset();
        }

        public void Reset()
        {
            output = 0xFFFF;
            polarity = 0;
            configuration = 0xFFFF;
            pointer = 0;
            Reads = 0;
        }

        /// Pin levels (bit n = pin n), high unless pressed.
        public ushort Pins { get; private set; } = 0xFFFF;
        /// Transfers that read the chip since reset.
        public ulong Reads { get; private set; }

        public void Press(int pin) => Pins = (ushort)(Pins & ~(1 << pin));
        public void Release(int pin) => Pins = (ushort)(Pins | (1 << pin));

        public void Write(byte[] data)
        {
            if(data.Length == 0)
            {
                return;
            }
            pointer = (byte)(data[0] & 7);
            for(var i = 1; i < data.Length; i++)
            {
                WriteRegister(pointer, data[i]);
                pointer = (byte)(pointer ^ 1);
            }
        }

        public byte[] Read(int count = 1)
        {
            Reads++;
            var r = new byte[Math.Max(count, 0)];
            for(var i = 0; i < r.Length; i++)
            {
                r[i] = ReadRegister(pointer);
                pointer = (byte)(pointer ^ 1);
            }
            return r;
        }

        public void FinishTransmission()
        {
        }

        private byte ReadRegister(byte register)
        {
            var port = register & 1;
            ushort value;
            switch(register >> 1)
            {
                case 0:
                    var levels = (ushort)((Pins & configuration) | (output & ~configuration));
                    value = (ushort)(levels ^ (polarity & configuration));
                    break;
                case 1: value = output; break;
                case 2: value = polarity; break;
                default: value = configuration; break;
            }
            return (byte)(value >> (8 * port));
        }

        private void WriteRegister(byte register, byte value)
        {
            var shift = 8 * (register & 1);
            var mask = (ushort)~(0xFF << shift);
            switch(register >> 1)
            {
                case 0: break;  // Input Port: read only
                case 1: output = (ushort)((output & mask) | (value << shift)); break;
                case 2: polarity = (ushort)((polarity & mask) | (value << shift)); break;
                default: configuration = (ushort)((configuration & mask) | (value << shift)); break;
            }
        }

        private ushort output, polarity, configuration;
        private byte pointer;
    }
}
