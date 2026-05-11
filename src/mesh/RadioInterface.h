#pragma once

#include "FskParams.h"
#include "MemoryPool.h"
#include "MeshTypes.h"
#include "Observer.h"
#include "PointerQueue.h"
#include "airtime.h"
#include "error.h"
#include <atomic>
#include <memory>

#if HAS_LORA_FEM
#include "LoRaFEMInterface.h"
#endif

// Forward decl to avoid a direct include of generated config headers / full LoRaConfig definition in this widely-included file.
typedef struct _meshtastic_Config_LoRaConfig meshtastic_Config_LoRaConfig;

#define MAX_TX_QUEUE 16 // max number of packets which can be waiting for transmission

#define MAX_LORA_PAYLOAD_LEN 255 // max length of 255 per Semtech's datasheets on SX12xx
#define MESHTASTIC_HEADER_LENGTH 16
#define MESHTASTIC_PKC_OVERHEAD 12

#define PACKET_FLAGS_HOP_LIMIT_MASK 0x07
#define PACKET_FLAGS_WANT_ACK_MASK 0x08
#define PACKET_FLAGS_VIA_MQTT_MASK 0x10
#define PACKET_FLAGS_HOP_START_MASK 0xE0
#define PACKET_FLAGS_HOP_START_SHIFT 5

/**
 * This structure has to exactly match the wire layout when sent over the radio link.  Used to keep compatibility
 * with the old radiohead implementation.
 */
typedef struct {
    NodeNum to, from; // can be 1 byte or four bytes

    PacketId id; // can be 1 byte or 4 bytes

    /**
     * Usage of flags:
     *
     * The bottom three bits of flags are use to store hop_limit when sent over the wire.
     **/
    uint8_t flags;

    /** The channel hash - used as a hint for the decoder to limit which channels we consider */
    uint8_t channel;

    // Last byte of the NodeNum of the next-hop for this packet
    uint8_t next_hop;

    // Last byte of the NodeNum of the node that will relay/relayed this packet
    uint8_t relay_node;
} PacketHeader;

/**
 * This structure represent the structured buffer : a PacketHeader then the payload. The whole is
 * MAX_LORA_PAYLOAD_LEN + 1 length
 * It makes the use of its data easier, and avoids manipulating pointers (and potential non aligned accesses)
 */
typedef struct {
    /** The header, as defined just before */
    PacketHeader header;

    /** The payload, of maximum length minus the header, aligned just to be sure */
    uint8_t payload[MAX_LORA_PAYLOAD_LEN + 1 - sizeof(PacketHeader)] __attribute__((__aligned__));

} RadioBuffer;

/**
 * Basic operations all radio chipsets must implement.
 *
 * This defines the SOLE API for talking to radios (because soon we will have alternate radio implementations)
 */
class RadioInterface
{
    friend class MeshRadio; // for debugging we let that class touch pool

    CallbackObserver<RadioInterface, void *> configChangedObserver =
        CallbackObserver<RadioInterface, void *>(this, &RadioInterface::reloadConfig);

    CallbackObserver<RadioInterface, void *> preflightSleepObserver =
        CallbackObserver<RadioInterface, void *>(this, &RadioInterface::preflightSleepCb);

    CallbackObserver<RadioInterface, void *> notifyDeepSleepObserver =
        CallbackObserver<RadioInterface, void *>(this, &RadioInterface::notifyDeepSleepCb);

  protected:
    bool disabled = false;

    float bw = 125;
    uint8_t sf = 9;
    uint8_t cr = 5;

    static constexpr uint8_t NUM_SYM_CAD =
        2; // Number of symbols used for CAD, 2 is the default since RadioLib 6.3.0 as per AN1200.48
    static constexpr uint8_t NUM_SYM_CAD_24GHZ =
        4; // Number of symbols used for CAD in 2.4 GHz, 4 is recommended in AN1200.22 of SX1280
    uint32_t slotTimeMsec = computeSlotTimeMsec();
    uint16_t preambleLength = 16; // 8 is default, but we use longer to increase the amount of sleep time when receiving
    static constexpr uint16_t preambleLengthDefault =
        16; // 8 is default, but we use longer to increase the amount of sleep time when receiving
    static constexpr uint16_t wideLoraPreambleLengthDefault = 12; // 12 is default for wide Lora
    uint32_t preambleTimeMsec = 165;                              // calculated on startup, this is the default for LongFast
    static constexpr uint32_t PROCESSING_TIME_MSEC =
        4500;                           // time to construct, process and construct a packet again (empirically determined)
    static constexpr uint8_t CWmin = 3; // minimum CWsize
    static constexpr uint8_t CWmax = 8; // maximum CWsize

    meshtastic_MeshPacket *sendingPacket = NULL; // The packet we are currently sending
    uint32_t lastTxStart = 0L;

    uint32_t computeSlotTimeMsec();

    /**
     * A temporary buffer used for sending/receiving packets, sized to hold the biggest buffer we might need
     * */
    RadioBuffer radioBuffer __attribute__((__aligned__));
    /**
     * Enqueue a received packet for the registered receiver
     */
    void deliverToReceiver(meshtastic_MeshPacket *p);

  public:
    /** pool is the pool we will alloc our rx packets from
     */
    RadioInterface();

    virtual ~RadioInterface() {}

    /**
     * Coerce LoRa config fields (bandwidth/spread_factor) derived from presets.
     * This is used during early bootstrapping so UIs that display these fields directly remain consistent.
     */
    // static void bootstrapLoRaConfigFromPreset(meshtastic_Config_LoRaConfig &loraConfig); // maybe superseded?

    /**
     * Return true if we think the board can go to sleep (i.e. our tx queue is empty, we are not sending or receiving)
     *
     * This method must be used before putting the CPU into deep or light sleep.
     */
    virtual bool canSleep() { return true; }

    virtual bool wideLora() { return false; }

    /// Prepare hardware for sleep.  Call this _only_ for deep sleep, not needed for light sleep.
    virtual bool sleep() { return true; }

    /// Disable this interface (while disabled, no packets can be sent or received)
    void disable()
    {
        disabled = true;
        sleep();
    }

    /**
     * Send a packet (possibly by enquing in a private fifo).  This routine will
     * later free() the packet to pool.  This routine is not allowed to stall.
     * If the txmit queue is full it might return an error
     */
    virtual ErrorCode send(meshtastic_MeshPacket *p) = 0;

    /** Return TX queue status */
    [[nodiscard]] virtual meshtastic_QueueStatus getQueueStatus()
    {
        meshtastic_QueueStatus qs;
        qs.res = qs.mesh_packet_id = qs.free = qs.maxlen = 0;
        return qs;
    }

    /** Attempt to cancel a previously sent packet.  Returns true if a packet was found we could cancel */
    virtual bool cancelSending(NodeNum from, PacketId id) { return false; }

    /** Attempt to find a packet in the TxQueue. Returns true if the packet was found. */
    virtual bool findInTxQueue(NodeNum from, PacketId id) { return false; }

    // methods from radiohead

    /// Initialise the Driver transport hardware and software.
    /// Make sure the Driver is properly configured before calling init().
    /// \return true if initialisation succeeded.
    virtual bool init();

    /// Apply any radio provisioning changes
    /// Make sure the Driver is properly configured before calling init().
    /// \return true if initialisation succeeded.
    virtual bool reconfigure();

    /** The delay to use for retransmitting dropped packets */
    [[nodiscard]] uint32_t getRetransmissionMsec(const meshtastic_MeshPacket *p);

    /** The delay to use when we want to send something */
    [[nodiscard]] uint32_t getTxDelayMsec();

    /** The CW to use when calculating SNR_based delays */
    [[nodiscard]] uint8_t getCWsize(float snr);

    /** The worst-case SNR_based packet delay */
    [[nodiscard]] uint32_t getTxDelayMsecWeightedWorst(float snr);

    /** Returns true if we should rebroadcast early like a ROUTER */
    [[nodiscard]] bool shouldRebroadcastEarlyLikeRouter(meshtastic_MeshPacket *p);

    /** The delay to use when we want to flood a message. Use a weighted scale based on SNR */
    [[nodiscard]] uint32_t getTxDelayMsecWeighted(meshtastic_MeshPacket *p);

    /** If the packet is not already in the late rebroadcast window, move it there */
    virtual void clampToLateRebroadcastWindow(NodeNum from, PacketId id) { return; }

    /**
     * If there is a packet pending TX in the queue with a worse hop limit, remove it pending replacement with a better version
     * @return Whether a pending packet was removed
     */
    virtual bool removePendingTXPacket(NodeNum from, PacketId id, uint32_t hop_limit_lt) { return false; }

    /**
     * Calculate airtime per
     * https://www.rs-online.com/designspark/rel-assets/ds-assets/uploads/knowledge-items/application-notes-for-the-internet-of-things/LoRa%20Design%20Guide.pdf
     * section 4
     *
     * @return num msecs for the packet
     */
    [[nodiscard]] uint32_t getPacketTime(const meshtastic_MeshPacket *p, bool received = false);
    [[nodiscard]] virtual uint32_t getPacketTime(uint32_t totalPacketLen, bool received = false) = 0;

    /**
     * Get the channel we saved.
     */
    [[nodiscard]] uint32_t getChannelNum();

    /**
     * Get the frequency we saved.
     */
    [[nodiscard]] virtual float getFreq();

    /// Some boards (1st gen Pinetab Lora module) have broken IRQ wires, so we need to poll via i2c registers
    virtual bool isIRQPending() { return false; }

    /**
     * If the radio chip exposes a factory-burned 64-bit EUI (LR1110 family),
     * write the 8 bytes into out[] and return true. SX126x and other chips
     * with no UID register return false; out[] is left untouched.
     *
     * Used by the HardwareInventoryModule to surface the radio EUI as a
     * supplementary inventory accessor on LR1110-equipped boards. The
     * canonical inventory ID is always the MCU OTP (see PlatformUID.h);
     * the radio EUI is auxiliary.
     */
    virtual bool getRadioEUI(uint8_t out[8])
    {
        (void)out;
        return false;
    }

    /**
     * Switch the radio out of LoRa and into GFSK mode with the given
     * config. Returns true on success, false if the radio doesn't
     * support runtime FSK switching (the default base implementation).
     *
     * After fskBegin succeeds, the chip is in FSK mode. The caller is
     * responsible for calling fskEnd() to return to LoRa before any
     * normal mesh traffic resumes; until then no LoRa packets will be
     * sent or received. Used by FskSideChannelModule (port 362).
     */
    virtual bool fskBegin(const FskParams &p)
    {
        (void)p;
        return false;
    }

    /**
     * Transmit a raw FSK frame. Blocks until sent or error. The radio
     * must already be in FSK mode (fskBegin previously succeeded).
     * Returns the underlying RadioLib error code; 0 on success.
     */
    virtual int16_t fskTransmit(const uint8_t *data, size_t len)
    {
        (void)data;
        (void)len;
        return -1;
    }

    /**
     * Receive a single FSK frame, blocking up to timeoutMs. The radio
     * must already be in FSK mode.
     *
     * On success returns the RadioLib error code 0 and writes the frame
     * length to *outLen, RSSI to *outRssi (if non-null). On timeout
     * returns the RadioLib timeout error.
     */
    virtual int16_t fskReceive(uint8_t *buf, size_t cap, size_t *outLen, uint32_t timeoutMs, int16_t *outRssi)
    {
        (void)buf;
        (void)cap;
        (void)outLen;
        (void)timeoutMs;
        (void)outRssi;
        return -1;
    }

    /**
     * Restore LoRa mode and resume normal mesh receive. Must be called
     * to undo a successful fskBegin. After this returns true, normal
     * mesh traffic flows again.
     */
    virtual bool fskEnd() { return false; }

    /**
     * Multi-SF / multi-channel passive scan support (port 358 RAW_RECV
     * cap-hi bit 2, B1).  Switch the LoRa radio onto a transient
     * (cf_hz, sf, bw_khz) slot for the caller to dwell on.
     *
     *  - cf_hz   : carrier frequency in hertz (e.g. 903_000_000).
     *  - sf      : LoRa spreading factor (7..12).
     *  - bw_khz  : bandwidth in kHz (typically 125 / 250 / 500).
     *
     * Returns true on success, false if the radio family cannot
     * runtime-retune.  Default base implementation returns false.
     * Caller must invoke ``scanEnd()`` to restore the operator's
     * configured LoRa channel before normal mesh traffic resumes.
     *
     * Concurrency: must be called with the TX path muted
     * (BlackoutModule sticky mute is the recommended cooperator), and
     * never re-entrantly while a scan is in progress.  RawRecvModule
     * (port 358) drives this from its OSThread runOnce(), so the
     * mesh-stack TX gate sees a quiescent radio for the dwell window.
     */
    virtual bool scanBegin(uint32_t cf_hz, uint8_t sf, uint16_t bw_khz)
    {
        (void)cf_hz;
        (void)sf;
        (void)bw_khz;
        return false;
    }

    /**
     * Restore the operator's configured LoRa channel after a successful
     * ``scanBegin()`` chain.  After this returns true, normal mesh
     * traffic flows again.  Returns false on radios that don't support
     * scan retuning, or on a low-level RadioLib error.
     */
    virtual bool scanEnd() { return false; }

    /**
     * Per-packet RF metadata captured at addReceiveMetadata() time and
     * looked up later by RawRecvModule (port 358) when packing the v2
     * observation header.
     *
     * The RX worker thread snapshots into a small (from, id)-keyed ring
     * because the packet is enqueued and may not be consumed by the
     * RawRecvModule before the next RX overwrites the radio's status
     * registers. The ring is small (4 entries); a missing match means
     * the metadata aged out and the observation goes out with the
     * matching ext_flags bit cleared.
     *
     * **Single-RX-flow invariant.** Each receive event must produce at
     * most one recordRxRfMeta() call before the matching packet is
     * dispatched, and the matching packet must be looked up at most
     * once. The (from, id) tuple is not unique on its own — Meshtastic
     * preserves the originator's id across rebroadcasts, so a relayed
     * copy of the same originator packet legitimately collides with the
     * original — and the ring's highest-seq tie-break only restores
     * "most-recent reception wins" if the producer and consumer fire in
     * the same order as the underlying RX events. A future refactor
     * that fans an RX out to multiple producers, or replays the same
     * MeshPacket through dispatch more than once, would break the
     * tie-break and start misattributing CFO between hops; if you're
     * adding a parallel RX path, design a non-(from,id) correlator
     * (e.g. a monotonic per-RX sequence stamp threaded through
     * MeshPacket) instead of widening this ring.
     *
     * Concurrency: the producer is the radio worker thread (single
     * writer); the consumer is the router/dispatch thread (single
     * reader). A seqlock-style sequence stamp on each slot lets the
     * reader detect torn reads (writer mid-update) and pick the
     * highest-seq match.
     */
    struct RxRfMeta {
        uint32_t from;            // mp->from
        uint32_t id;              // mp->id
        int32_t  cfoHz;           // signed Hz
        bool     cfoValid;
        int8_t   noiseFloorDbm;   // INT8_MIN if not measured
        bool     noiseFloorValid;
    };

    /// Snapshot RF metadata for the just-received packet. Called by each
    /// RadioLib subclass from addReceiveMetadata(); the RawRecvModule
    /// looks the data up by (from, id).
    void recordRxRfMeta(uint32_t from, uint32_t id, int32_t cfoHz, bool cfoValid,
                        int8_t noiseFloorDbm = INT8_MIN, bool noiseFloorValid = false);

    /// Look up the most recent matching snapshot. Returns true and fills
    /// *out if found; false otherwise (caller treats the match as
    /// "metadata unavailable" and clears the corresponding ext_flags bits).
    bool lookupRxRfMeta(uint32_t from, uint32_t id, RxRfMeta *out) const;

    /// Read the operator's currently-configured LoRa modem parameters.
    /// All fields are filled best-effort; freq_hz comes from the saved
    /// center frequency (MHz scaled to Hz). Always returns true on
    /// configured radios — the caller decides whether MODEM_CONFIG_VALID
    /// applies (currently: yes whenever sf is in 5..12).
    void getModemConfig(uint8_t *outSf, uint32_t *outBwHz, uint8_t *outCr,
                        uint32_t *outFreqHz, uint16_t *outPreambleLen) const;

    /**
     * Identifies the radio family so a host querying device-errors
     * (RadioDiagnosticsModule, port 363) knows how to decode the
     * 16-bit chip-specific error bitmap.
     *
     * 0 = unknown / unsupported
     * 1 = SX126x family (SX1261 / SX1262 / SX1268)
     * 2 = LR11x0 family (LR1110 / LR1120 / LR1121)
     */
    virtual uint8_t getRadioFamily() const { return 0; }

    /**
     * Read the chip's latched device-error bitmap. The bit layout is
     * chip-specific — the host correlates with `getRadioFamily()` to
     * decode. Returns true if the read succeeded and *out is valid;
     * false if the radio doesn't support this query.
     */
    virtual bool getDeviceErrors(uint16_t *out)
    {
        (void)out;
        return false;
    }

    /**
     * Clear the chip's latched device-error bitmap. Returns true on
     * success.
     */
    virtual bool clearDeviceErrors() { return false; }

    // Whether we use the default frequency slot given our LoRa config (region and modem preset)
    static bool uses_default_frequency_slot;

    // Whether we have a custom channel name
    static bool uses_custom_channel_name;

    static bool checkOrClampConfigLora(meshtastic_Config_LoRaConfig &loraConfig, bool clamp);

    // Check if a candidate region is compatible and valid.
    static bool validateConfigRegion(const meshtastic_Config_LoRaConfig &loraConfig);

    // Check if a candidate radio configuration is valid.
    static bool validateConfigLora(const meshtastic_Config_LoRaConfig &loraConfig);

    // Make a candidate radio configuration valid, even if it isn't.
    static void clampConfigLora(meshtastic_Config_LoRaConfig &loraConfig);

  protected:
    int8_t power = 17; // Set by applyModemConfig()

    /// Recent-RX metadata ring backing recordRxRfMeta / lookupRxRfMeta.
    /// 4 slots is enough for any plausible inter-packet processing lag —
    /// LoRa airtime makes back-to-back RX in under a few ms unrealistic.
    /// Each slot pairs the value with a seqlock-style sequence stamp the
    /// reader uses to detect torn writes (see RxRfMeta doc above).
    /// `seq == 0` means the slot is empty / mid-write.
    struct RxRfMetaSlot {
        RxRfMeta data{};
        std::atomic<uint32_t> seq{0};
    };
    static constexpr size_t RX_RF_META_RING = 4;
    RxRfMetaSlot rxRfMetaRing[RX_RF_META_RING];
    size_t       rxRfMetaNext = 0;
    std::atomic<uint32_t> rxRfMetaSeqCounter{0};

    float savedFreq = 0.0f;
    uint32_t savedChannelNum = 0;

    /***
     * given a packet set sendingPacket and decode the protobufs into radiobuf.  Returns # of bytes to send (including the
     * PacketHeader & payload).
     *
     * Used as the first step of
     */
    [[nodiscard]] size_t beginSending(meshtastic_MeshPacket *p);

    /**
     * Some regulatory regions limit xmit power.
     * This function should be called by subclasses after setting their desired power.  It might lower it
     */
    void limitPower(int8_t MAX_POWER);

    /**
     * Save the frequency we selected for later reuse.
     */
    virtual void saveFreq(float savedFreq);

    /**
     * Save the channel we selected for later reuse.
     */
    virtual void saveChannelNum(uint32_t savedChannelNum);

  private:
    /**
     * Convert our modemConfig enum into wf, sf, etc...
     *
     * These parameters will be pull from the channelSettings global
     */
    void applyModemConfig();

    /// Return 0 if sleep is okay
    int preflightSleepCb(void *unused = NULL) { return canSleep() ? 0 : 1; }

    int notifyDeepSleepCb(void *unused = NULL);

    int reloadConfig(void *unused)
    {
        reconfigure();
        return 0;
    }
};

std::unique_ptr<RadioInterface> initLoRa();

/// Debug printing for packets
void printPacket(const char *prefix, const meshtastic_MeshPacket *p);
