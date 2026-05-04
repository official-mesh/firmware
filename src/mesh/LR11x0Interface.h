#pragma once
#if RADIOLIB_EXCLUDE_LR11X0 != 1
#include "RadioLibInterface.h"

/**
 * \brief Adapter for LR11x0 radio family. Implements common logic for child classes.
 * \tparam T RadioLib module type for LR11x0: SX1262, SX1268.
 */
template <class T> class LR11x0Interface : public RadioLibInterface
{
  public:
    LR11x0Interface(LockingArduinoHal *hal, RADIOLIB_PIN_TYPE cs, RADIOLIB_PIN_TYPE irq, RADIOLIB_PIN_TYPE rst,
                    RADIOLIB_PIN_TYPE busy);

    /// Initialise the Driver transport hardware and software.
    /// Make sure the Driver is properly configured before calling init().
    /// \return true if initialisation succeeded.
    virtual bool init() override;

    /// Apply any radio provisioning changes
    /// Make sure the Driver is properly configured before calling init().
    /// \return true if initialisation succeeded.
    virtual bool reconfigure() override;

    /// Prepare hardware for sleep.  Call this _only_ for deep sleep, not needed for light sleep.
    virtual bool sleep() override;

    bool isIRQPending() override { return lora.getIrqFlags() != 0; }

#ifdef LR11X0_AGC_RESET
    void resetAGC() override;
#endif

    /**
     * Factory-burned 64-bit chipEUI from OTP. Cached at init; immutable.
     * Used by HardwareInventoryModule (port 361) as a supplementary
     * inventory accessor on LR1110-equipped boards.
     */
    bool getRadioEUI(uint8_t out[8]) override
    {
        if (!chipEuiValid)
            return false;
        memcpy(out, cachedChipEui, 8);
        return true;
    }

    bool fskBegin(const FskParams &p) override;
    int16_t fskTransmit(const uint8_t *data, size_t len) override;
    int16_t fskReceive(uint8_t *buf, size_t cap, size_t *outLen, uint32_t timeoutMs, int16_t *outRssi) override;
    bool fskEnd() override;

    uint8_t getRadioFamily() const override { return 2; /* LR11x0 */ }
    bool getDeviceErrors(uint16_t *out) override;
    bool clearDeviceErrors() override;

  protected:
    /**
     * Specific module instance
     */
    T lora;

    /// Factory-burned chipEUI cached from OTP at init() time.
    uint8_t cachedChipEui[8] = {0};
    bool chipEuiValid = false;

    /**
     * Glue functions called from ISR land
     */
    virtual void disableInterrupt() override;

    /**
     * Enable a particular ISR callback glue function
     */
    virtual void enableInterrupt(void (*callback)()) { lora.setIrqAction(callback); }

    /** can we detect a LoRa preamble on the current channel? */
    virtual bool isChannelActive() override;

    /** are we actively receiving a packet (only called during receiving state) */
    virtual bool isActivelyReceiving() override;

    /**
     * Start waiting to receive a message
     */
    virtual void startReceive() override;

    /**
     *  We override to turn on transmitter power as needed.
     */
    virtual void configHardwareForSend() override;

    /**
     * Add SNR data to received messages
     */
    virtual void addReceiveMetadata(meshtastic_MeshPacket *mp) override;

    virtual void setStandby() override;

    uint32_t getPacketTime(uint32_t pl, bool received) override { return computePacketTime(lora, pl, received); }
};
#endif