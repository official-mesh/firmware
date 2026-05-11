#pragma once
#include "ProtobufModule.h"
#include <map>

/**
 * NodeInfo module for sending/receiving NodeInfos into the mesh
 */
class NodeInfoModule : public ProtobufModule<meshtastic_User>, private concurrency::OSThread
{
    /// The id of the last packet we sent, to allow us to cancel it if we make something fresher
    PacketId prevPacketId = 0;

    uint32_t currentGeneration = 0;

  public:
    /** Constructor
     * name is for debugging output
     */
    NodeInfoModule();

    /**
     * Send our NodeInfo into the mesh
     */
    void sendOurNodeInfo(NodeNum dest = NODENUM_BROADCAST, bool wantReplies = false, uint8_t channel = 0,
                         bool _shorterTimeout = false);

    /**
     * Schedule an immediate NodeInfo periodic check.
     * Used when external conditions change (for example time source quality).
     */
    void triggerImmediateNodeInfoCheck();

    /**
     * Reschedule the next NodeInfo broadcast to fire at a random time within
     * the configured broadcast interval. Used after identity rotation to avoid
     * a timing correlation between the rotation event and the first announcement.
     */
    void scheduleNodeInfoBroadcastRandom();

    /**
     * Clear the reply-suppression history. Called on privacy identity rotation so that
     * the suppression oracle cannot be used to correlate pre- and post-rotation identities:
     * an attacker who sends a crafted NodeInfo to N1 then probes post-rotation nodes for
     * suppressed replies would otherwise be able to identify N2 = N1.
     */
    void clearRecentlySeen() { lastNodeInfoSeen.clear(); }

  protected:
    /** Called to handle a particular incoming message

    @return true if you've guaranteed you've handled this message and no other handlers should be considered for it
    */
    virtual bool handleReceivedProtobuf(const meshtastic_MeshPacket &mp, meshtastic_User *p) override;

    /** Called to alter received User protobuf */
    virtual void alterReceivedProtobuf(meshtastic_MeshPacket &mp, meshtastic_User *p) override;

    /** Messages can be received that have the want_response bit set.  If set, this callback will be invoked
     * so that subclasses can (optionally) send a response back to the original sender.  */
    virtual meshtastic_MeshPacket *allocReply() override;

    /** Does our periodic broadcast */
    virtual int32_t runOnce() override;

  private:
    bool shorterTimeout = false;
    bool suppressReplyForCurrentRequest = false;
    std::map<NodeNum, uint32_t> lastNodeInfoSeen;

    void pruneLastNodeInfoCache();
};

extern NodeInfoModule *nodeInfoModule;
