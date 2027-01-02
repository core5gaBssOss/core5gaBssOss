# Wires tools/sbi-codegen into the build: generates C++ DTOs + JSON
# serializers from the R19 3GPP OpenAPI YAML and compiles them into the
# sbi_generated library. See docs/DECISIONS.md ADR-0010 for why this exists
# (a custom generator) instead of openapi-generator.
#
# KNOWN LIMITATION: relies on `python3` on PATH having jinja2 and pyyaml
# installed (not vcpkg-managed -- there is no vcpkg C++ substitute for a
# Python code generator). CI installs these explicitly; see
# .github/workflows/ci.yml. Adding or removing a *pilot* YAML file, or a
# schema that changes which output file-group appears, needs a CMake
# re-configure for the file(GLOB) below to notice new/removed generated
# files -- a known limitation of globbing dynamically-generated sources,
# not silently hidden.

set(SBI_CODEGEN_SCRIPT ${CMAKE_SOURCE_DIR}/tools/sbi-codegen/generate.py)
set(SBI_CODEGEN_SPECS_DIR ${CMAKE_SOURCE_DIR}/specs/5G_APIs-REL-19)
set(SBI_GENERATED_DIR ${CMAKE_BINARY_DIR}/generated/sbi_gen)

set(SBI_CODEGEN_PILOT_FILES
    TS29510_Nnrf_NFManagement.yaml
    TS29510_Nnrf_NFDiscovery.yaml
    TS29510_Nnrf_AccessToken.yaml
    TS29510_Nnrf_Bootstrapping.yaml
    TS29518_Namf_Communication.yaml
    TS29502_Nsmf_PDUSession.yaml
    TS29503_Nudm_UECM.yaml
    TS29503_Nudm_SDM.yaml
    TS29503_Nudm_UEAU.yaml
    TS29503_Nudm_EE.yaml
    TS29503_Nudm_PP.yaml
    TS29505_Subscription_Data.yaml
    TS29509_Nausf_UEAuthentication.yaml
    TS29507_Npcf_AMPolicyControl.yaml
    TS29512_Npcf_SMPolicyControl.yaml
    TS29514_Npcf_PolicyAuthorization.yaml
    TS29509_Nausf_SoRProtection.yaml
    TS29509_Nausf_UPUProtection.yaml
    TS29544_Nspaf_SecuredPacket.yaml
    TS32291_Nchf_ConvergedCharging.yaml
    TS32291_Nchf_OfflineOnlyCharging.yaml
    TS29594_Nchf_SpendingLimitControl.yaml
    TS29519_Policy_Data.yaml
    TS29571_CommonData.yaml
    TS29535_Naanf_AKMA.yaml
    # ADR-0907: NSSAAF (TS 29.526), both of its API files.
    TS29526_Nnssaaf_NSSAA.yaml
    TS29526_Nnssaaf_AIW.yaml
    TS29673_Nucmf_UERCM.yaml
    TS29675_Nucmf_Provisioning.yaml
    TS29556_Neasdf_DNSContext.yaml
    TS29556_Neasdf_BaselineDNSPattern.yaml
    TS29565_Ntsctsf_ASTI.yaml
    TS29565_Ntsctsf_QoSandTSCAssistance.yaml
    TS29573_N32_Handshake.yaml
    TS29573_JOSEProtectedMessageForwarding.yaml
    TS29573_SeppTelescopicFqdnMapping.yaml
    TS29531_Nnssf_NSSelection.yaml
    TS29531_Nnssf_NSSAIAvailability.yaml
    TS29521_Nbsf_Management.yaml
    TS29551_Nnef_PFDmanagement.yaml
    TS29541_Nnef_SMService.yaml
    TS29591_Nnef_UEId.yaml
    TS29591_Nnef_DNAIMapping.yaml
    TS29522_DNAIMapping.yaml
    TS29522_TrafficInfluence.yaml
    TS29122_AsSessionWithQoS.yaml
    TS29122_ChargeableParty.yaml
    TS29122_CommonData.yaml
    TS29122_CpProvisioning.yaml
    TS29122_DeviceTriggering.yaml
    TS29122_ECRControl.yaml
    TS29122_GMDviaMBMSbyMB2.yaml
    TS29122_GMDviaMBMSbyxMB.yaml
    TS29122_MonitoringEvent.yaml
    TS29122_MsisdnLessMoSms.yaml
    TS29122_NIDD.yaml
    TS29122_NpConfiguration.yaml
    TS29122_PfdManagement.yaml
    TS29122_RacsParameterProvisioning.yaml
    TS29122_ReportingNetworkStatus.yaml
    TS29122_ResourceManagementOfBdt.yaml
    TS29522_5GLANParameterProvision.yaml
    TS29522_ACSParameterProvision.yaml
    TS29522_AddressingParamProvision.yaml
    TS29522_AIoT.yaml
    TS29522_AKMA.yaml
    TS29522_AMInfluence.yaml
    TS29522_AMPolicyAuthorization.yaml
    TS29522_AnalyticsExposure.yaml
    TS29522_ApplyingBdtPolicy.yaml
    TS29522_ASTI.yaml
    TS29522_CagInfoParamProvision.yaml
    TS29522_DataReportingProvisioning.yaml
    TS29522_DataReporting.yaml
    TS29522_EASDeployment.yaml
    TS29522_EcsAddressProvision.yaml
    TS29522_GroupParametersProvisioning.yaml
    TS29522_ImsEventExposure.yaml
    TS29522_ImsParamProvision.yaml
    TS29522_ImsSessionManagement.yaml
    TS29522_IPTVConfiguration.yaml
    TS29522_LpiParameterProvision.yaml
    TS29522_MBSGroupMsgDelivery.yaml
    TS29522_MBSSession.yaml
    TS29522_MBSTMGI.yaml
    TS29522_MBSUserDataIngestSession.yaml
    TS29522_MBSUserService.yaml
    TS29522_MemberUESelectionAssistance.yaml
    TS29522_MoLcsNotify.yaml
    TS29522_MSEventExposure.yaml
    TS29522_NIDDConfigurationTrigger.yaml
    TS29522_PDTQPolicyNegotiation.yaml
    TS29522_RSLPPIParametersProvisioning.yaml
    TS29522_ServiceParameter.yaml
    TS29522_SliceParamProvision.yaml
    TS29522_TimeSyncExposure.yaml
    TS29522_UAVFlightAssistance.yaml
    TS29522_UEAddress.yaml
    TS29522_UEId.yaml
    TS29522_VFLInference.yaml
    TS29522_VFLNFDiscovery.yaml
    TS29522_VFLTraining.yaml
    TS29591_Nnef_EASDeployment.yaml
    TS29570_Nscp_EventExposure.yaml
    TS29511_N5g-eir_EquipmentIdentityCheck.yaml
    TS29540_Nsmsf_SMService.yaml
    TS29577_Nipsmgw_SMService.yaml
    TS29579_Niwmsc_SMService.yaml
    TS29515_Ngmlc_Location.yaml
    TS29572_Nlmf_Location.yaml
    TS29572_Nlmf_Broadcast.yaml
    TS29572_Nlmf_DataExposure.yaml
    TS29504_Nudr_GroupIDmap.yaml
    TS29518_Namf_Location.yaml
    TS29518_Namf_EventExposure.yaml
    TS29518_Namf_AIoT.yaml
    TS29518_Namf_MBSBroadcast.yaml
    TS29518_Namf_MBSCommunication.yaml
    TS29518_Namf_MT.yaml
    TS29508_Nsmf_EventExposure.yaml
    TS29542_Nsmf_NIDD.yaml
    TS29503_Nudm_MT.yaml
    TS29503_Nudm_NIDDAU.yaml
    TS29503_Nudm_RSDS.yaml
    TS29503_Nudm_SSAU.yaml
    TS29503_Nudm_UEID.yaml
    TS29564_Nupf_EventExposure.yaml
    TS29564_Nupf_GetUEPrivateIPaddrAndIdentifiers.yaml
    TS29523_Npcf_EventExposure.yaml
    TS29525_Npcf_UEPolicyControl.yaml
    TS29534_Npcf_AMPolicyAuthorization.yaml
    TS29532_Nmbsmf_MBSSession.yaml
    TS29580_Nmbsf_MBSUserService.yaml
    TS29580_Nmbsf_MBSUserDataIngestSession.yaml
    TS29581_Nmbstf_DistSession.yaml
    TS29537_Npcf_MBSPolicyAuthorization.yaml
    TS29537_Npcf_MBSPolicyControl.yaml
    TS29543_Npcf_PDTQPolicyControl.yaml
    TS29554_Npcf_BDTPolicyControl.yaml
    TS29541_Nnef_SMContext.yaml
    TS29256_Nnef_Authentication.yaml
    TS29255_Naf_Authentication.yaml
    # ADR-0796: the HSS's UDM-HSS interworking services (TS 29.563).
    TS29563_Nhss_UEAU.yaml
    TS29563_Nhss_SDM.yaml
    TS29563_Nhss_UECM.yaml
    TS29563_Nhss_EE.yaml
    TS29563_Nhss_PP.yaml
    TS29562_Nhss_imsUEAU.yaml
    TS29562_Nhss_imsUECM.yaml
    TS29562_Nhss_imsSDM.yaml
    TS29562_Nhss_imsEE.yaml
    TS29175_Nimsas_ImsEE.yaml
    TS29175_Nimsas_ImsParameterProvision.yaml
    TS29175_Nimsas_SessionEventControl.yaml
    TS29175_Nimsas_MediaControl.yaml
    TS29175_Nimsas_ImsSessionManagement.yaml
    TS29577_Nrouter_SMService.yaml
    TS29538_MSGG_BGDelivery.yaml
    TS29538_MSGG_L3GDelivery.yaml
    TS29538_MSGG_N3GDelivery.yaml
    TS29538_MSGS_ASRegistration.yaml
    TS29538_MSGS_MSGDelivery.yaml
    TS29538_MSGS_TopiclistEvent.yaml
    TS29392_MMTel_CallControl.yaml
    TS29392_MMTel_CallEvent.yaml
    TS29392_MMTel_DCAppCall.yaml
    TS29392_MMTel_DCAppManagement.yaml
    TS29176_Nmf_MRM.yaml
    TS29562_Nhss_gbaUEAU.yaml
    TS29562_Nhss_gbaSDM.yaml
    TS29309_Nbsp_GBA.yaml
    TS29591_Nnef_ECSAddress.yaml
    TS29558_Eees_EASRegistration.yaml
    TS24558_Eees_EASDiscovery.yaml
    TS24558_Eees_EECRegistration.yaml
    TS24558_Eees_EASInformationProvisioning.yaml
    TS29558_Eees_EECContextRelocation.yaml
    TS24558_Eees_AppContextRelocation.yaml
    TS24558_Eees_ACREvents.yaml
    TS29558_Eees_ACRManagementEvent.yaml
    TS29558_Eees_ACRStatusUpdate.yaml
    TS29558_Eees_AppClientInformation.yaml
    TS29558_Ecas_SelectedEES.yaml
    TS29558_Eees_ACRParameterInformation.yaml
    TS29558_Eees_CommonEASAnnouncement.yaml
    TS29558_Eees_UEIdentifier.yaml
    TS29558_Eees_UELocation.yaml
    TS29558_Eees_SessionWithQoS.yaml
    TS29558_Eees_TrafficInfluenceEAS.yaml
    TS29558_Eecs_EESRegistration.yaml
    TS29558_Eecs_TargetEESDiscovery.yaml
    TS29558_Eecs_ECSServiceProvisioning.yaml
    TS29558_Eecs_ECSDiscovery.yaml
    TS29558_Eecs_ACREvents.yaml
    TS29549_SS_ADAE_EdgeLoadAnalytics.yaml
    TS29549_SS_ADAE_LocationRelatedUeGroupAnalytics.yaml
    TS29549_SS_ADAE_ServiceApiAnalytics.yaml
    TS29549_SS_ADAE_SliceUsagePatternAnalytics.yaml
    TS29549_SS_ADAE_VALPerformanceAnalytics.yaml
    TS29549_SS_ADCCF_DataCollection.yaml
    TS29548_SDD_BDT.yaml
    TS29548_SDD_DDContext.yaml
    TS29548_SDD_DataStorage.yaml
    TS29548_SDD_PolicyConfiguration.yaml
    TS29548_SDD_TransmissionQualityMeasurement.yaml
    TS29548_SDD_Transmission.yaml
    TS29549_SS_Events.yaml
    TS29549_SS_LocationHistoryInfoEvent.yaml
    TS29549_SS_LocationReporting.yaml
    TS29549_SS_LocationAreaInfoRetrieval.yaml
    TS29549_SS_VALServiceAreaConfiguration.yaml
    TS29549_SS_GroupManagement.yaml
    TS29549_SS_IdmParameterProvisioning.yaml
    TS29549_SS_KMParametersProvisioning.yaml
    TS29549_SS_NetworkResourceAdaptation.yaml
    TS29549_SS_NetworkResourceMonitoring.yaml
    TS29549_SS_UserProfileRetrieval.yaml
    TS29549_SS_VALServiceData.yaml
    TS29558_Eecs_EASInfoManagement.yaml
    TS24558_Eecs_ServiceProvisioning.yaml
    TS29257_UAE_C2OperationModeManagement.yaml
    TS29257_UAE_ChangeUSSManagement.yaml
    TS29257_UAE_DAASupport.yaml
    TS29257_UAE_FlightPathMonitoring.yaml
    TS29257_UAE_NTZManagement.yaml
    TS29257_UAE_FlightRouteSupport.yaml
    TS29257_UAE_RealtimeUAVStatus.yaml
    TS29257_UAE_UAVDynamicInfo.yaml
    TS29486_VAE_HDMapDynamicInfo.yaml
    TS29486_VAE_ServiceContinuity.yaml
    TS29486_VAE_ApplicationRequirement.yaml
    TS29486_VAE_DynamicGroup.yaml
    TS29486_VAE_MessageDelivery.yaml
    TS29486_VAE_PC5ProvisioningRequirement.yaml
    TS29486_VAE_ServiceAndQoSControlInfo.yaml
    TS29486_VAE_SessionOrientedService.yaml
    TS29486_VAE_V2PApplicationRequirement.yaml
    TS29486_VAE_V2VConfigRequirement.yaml
    TS29522_ECSAddress.yaml
    TS29591_Nnef_EventExposure.yaml
    TS29517_Naf_EventExposure.yaml
    TS26512_EventExposure.yaml
    TS29591_Nnef_TrafficInfluenceData.yaml
    TS29519_Application_Data.yaml
    TS29519_Exposure_Data.yaml
    TS29369_Nadm_DM.yaml
    TS29369_Nadm_Sec.yaml
    TS29569_Naiotf_AIoT.yaml
    TS29591_Nnef_Inference.yaml
    TS29530_Naf_Inference.yaml
    TS29520_Nnwdaf_EventsSubscription.yaml
    TS29591_Nnef_Training.yaml
    TS29530_Naf_Training.yaml
    TS29591_Nnef_VFLInference.yaml
    TS29520_Nnwdaf_VFLInference.yaml
    TS29591_Nnef_VFLTraining.yaml
    TS29520_Nnwdaf_VFLTraining.yaml
    # ADR-0358: NWDAF Phase A -- the remaining six of its ten R19 service files, so the NF is
    # generated from its complete YAML surface (the full-coverage rule), not from four of ten.
    TS29520_Nnwdaf_AnalyticsInfo.yaml
    TS29520_Nnwdaf_DataManagement.yaml
    TS29520_Nnwdaf_MLModelMonitor.yaml
    TS29520_Nnwdaf_MLModelProvision.yaml
    TS29520_Nnwdaf_MLModelTraining.yaml
    TS29520_Nnwdaf_RoamingAnalytics.yaml
    TS29520_Nnwdaf_RoamingData.yaml
    # ADR-0365: MFAF (TS 29.576) -- all three of its R19 service files (3DA configuration,
    # 3CA delivery callbacks, ContextManagement transfer). Until now only FetchInstruction had
    # been generated, pulled in transitively; the NF is generated from its complete surface.
    TS29576_Nmfaf_3daDataManagement.yaml
    TS29576_Nmfaf_3caDataManagement.yaml
    TS29576_Nmfaf_ContextManagement.yaml
    # ADR-0794: CAPIF core function (TS 29.222), PR 1 -- API Provider Management and API Invoker
    # Management. They reference the Publish Service and Security APIs' types; PR 2 and PR 3 list
    # those files themselves.
    TS29222_CAPIF_API_Provider_Management_API.yaml
    TS29222_CAPIF_API_Invoker_Management_API.yaml
    # ADR-0794 PR 2: Publish Service and Discover Service.
    TS29222_CAPIF_Publish_Service_API.yaml
    TS29222_CAPIF_Discover_Service_API.yaml
    # ADR-0794 PR 3: Events and Security.
    TS29222_CAPIF_Events_API.yaml
    TS29222_CAPIF_Security_API.yaml
    # ADR-0993: the other CAPIF APIs and the AEF's own.
    TS29222_AEF_Security_API.yaml
    TS29222_CAPIF_Access_Control_Policy_API.yaml
    TS29222_CAPIF_Auditing_API.yaml
    TS29222_CAPIF_Logging_API_Invocation_API.yaml
    TS29222_CAPIF_Open_Discover_Service_API.yaml
    TS29222_CAPIF_Routing_Info_API.yaml
    # ADR-0366: DCCF (TS 29.574) -- both of its R19 service files (DataManagement, ContextManagement).
    # DataSubscription and the notification DTOs had been generated transitively from TS 29.575;
    # the subscription resources themselves had not.
    TS29574_Ndccf_DataManagement.yaml
    TS29574_Ndccf_ContextManagement.yaml
    TS29575_Nadrf_DataManagement.yaml
    TS29575_Nadrf_MLModelManagement.yaml
    # ADR-0276: NSACF (TS 29.536) -- both of its real R19 API files, so the NF is generated
    # from its complete YAML surface rather than half of it.
    TS29536_Nnsacf_NSAC.yaml
    TS29536_Nnsacf_SliceEventExposure.yaml
    # ADR-0400: UDSF (TS 29.598) -- both of its R19 API files, Nudsf_DataRepository and
    # Nudsf_Timer (the Timer YAML references the DataRepository's SearchExpression/SchemaId).
    TS29598_Nudsf_DataRepository.yaml
    TS29598_Nudsf_Timer.yaml
)
set(SBI_CODEGEN_PILOT_PATHS
    ${SBI_CODEGEN_SPECS_DIR}/TS29510_Nnrf_NFManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29510_Nnrf_NFDiscovery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29510_Nnrf_AccessToken.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29510_Nnrf_Bootstrapping.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29502_Nsmf_PDUSession.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29518_Namf_Communication.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_UECM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_SDM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_UEAU.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_EE.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_PP.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29505_Subscription_Data.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29509_Nausf_UEAuthentication.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29507_Npcf_AMPolicyControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29512_Npcf_SMPolicyControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29514_Npcf_PolicyAuthorization.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29509_Nausf_SoRProtection.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29509_Nausf_UPUProtection.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29544_Nspaf_SecuredPacket.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS32291_Nchf_ConvergedCharging.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS32291_Nchf_OfflineOnlyCharging.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29594_Nchf_SpendingLimitControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29519_Policy_Data.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29571_CommonData.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29526_Nnssaaf_NSSAA.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29526_Nnssaaf_AIW.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29673_Nucmf_UERCM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29675_Nucmf_Provisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29556_Neasdf_DNSContext.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29556_Neasdf_BaselineDNSPattern.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29531_Nnssf_NSSelection.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29531_Nnssf_NSSAIAvailability.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29521_Nbsf_Management.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29551_Nnef_PFDmanagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29541_Nnef_SMService.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_UEId.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_DNAIMapping.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_DNAIMapping.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_TrafficInfluence.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_AsSessionWithQoS.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_ChargeableParty.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_CommonData.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_CpProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_DeviceTriggering.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_ECRControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_GMDviaMBMSbyMB2.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_GMDviaMBMSbyxMB.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_MonitoringEvent.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_MsisdnLessMoSms.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_NIDD.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_NpConfiguration.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_PfdManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_RacsParameterProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_ReportingNetworkStatus.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29122_ResourceManagementOfBdt.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_5GLANParameterProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_ACSParameterProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_AddressingParamProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_AIoT.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_AKMA.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_AMInfluence.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_AMPolicyAuthorization.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_AnalyticsExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_ApplyingBdtPolicy.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_ASTI.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_CagInfoParamProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_DataReportingProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_DataReporting.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_EASDeployment.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_EcsAddressProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_GroupParametersProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_ImsEventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_ImsParamProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_ImsSessionManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_IPTVConfiguration.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_LpiParameterProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_MBSGroupMsgDelivery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_MBSSession.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_MBSTMGI.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_MBSUserDataIngestSession.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_MBSUserService.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_MemberUESelectionAssistance.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_MoLcsNotify.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_MSEventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_NIDDConfigurationTrigger.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_PDTQPolicyNegotiation.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_RSLPPIParametersProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_ServiceParameter.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_SliceParamProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_TimeSyncExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_UAVFlightAssistance.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_UEAddress.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_UEId.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_VFLInference.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_VFLNFDiscovery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_VFLTraining.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_EASDeployment.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29570_Nscp_EventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29511_N5g-eir_EquipmentIdentityCheck.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29540_Nsmsf_SMService.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29577_Nipsmgw_SMService.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29579_Niwmsc_SMService.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29515_Ngmlc_Location.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29572_Nlmf_Location.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29572_Nlmf_Broadcast.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29572_Nlmf_DataExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29504_Nudr_GroupIDmap.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29518_Namf_Location.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29518_Namf_EventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29518_Namf_AIoT.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29518_Namf_MBSBroadcast.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29518_Namf_MBSCommunication.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29518_Namf_MT.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29508_Nsmf_EventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29542_Nsmf_NIDD.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_MT.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_NIDDAU.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_RSDS.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_SSAU.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29503_Nudm_UEID.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29564_Nupf_EventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29564_Nupf_GetUEPrivateIPaddrAndIdentifiers.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29523_Npcf_EventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29525_Npcf_UEPolicyControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29534_Npcf_AMPolicyAuthorization.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29532_Nmbsmf_MBSSession.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29580_Nmbsf_MBSUserService.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29580_Nmbsf_MBSUserDataIngestSession.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29581_Nmbstf_DistSession.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29537_Npcf_MBSPolicyAuthorization.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29537_Npcf_MBSPolicyControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29543_Npcf_PDTQPolicyControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29554_Npcf_BDTPolicyControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29541_Nnef_SMContext.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29256_Nnef_Authentication.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29255_Naf_Authentication.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29563_Nhss_UEAU.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29563_Nhss_SDM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29563_Nhss_UECM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29563_Nhss_EE.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29563_Nhss_PP.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29562_Nhss_imsUEAU.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29562_Nhss_imsUECM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29562_Nhss_imsSDM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29562_Nhss_imsEE.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29175_Nimsas_ImsEE.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29175_Nimsas_ImsParameterProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29175_Nimsas_SessionEventControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29175_Nimsas_MediaControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29175_Nimsas_ImsSessionManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29577_Nrouter_SMService.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29538_MSGG_BGDelivery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29538_MSGG_L3GDelivery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29538_MSGG_N3GDelivery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29538_MSGS_ASRegistration.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29538_MSGS_MSGDelivery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29538_MSGS_TopiclistEvent.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29392_MMTel_CallControl.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29392_MMTel_CallEvent.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29392_MMTel_DCAppCall.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29392_MMTel_DCAppManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29176_Nmf_MRM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29562_Nhss_gbaUEAU.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29562_Nhss_gbaSDM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29309_Nbsp_GBA.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_ECSAddress.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_EASRegistration.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS24558_Eees_EASDiscovery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS24558_Eees_EECRegistration.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS24558_Eees_EASInformationProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_EECContextRelocation.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS24558_Eees_AppContextRelocation.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS24558_Eees_ACREvents.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_ACRManagementEvent.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_ACRStatusUpdate.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_AppClientInformation.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Ecas_SelectedEES.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_ACRParameterInformation.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_CommonEASAnnouncement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_UEIdentifier.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_UELocation.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_SessionWithQoS.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eees_TrafficInfluenceEAS.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eecs_EESRegistration.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eecs_TargetEESDiscovery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eecs_ECSServiceProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eecs_ECSDiscovery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eecs_ACREvents.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_ADAE_EdgeLoadAnalytics.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_ADAE_LocationRelatedUeGroupAnalytics.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_ADAE_ServiceApiAnalytics.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_ADAE_SliceUsagePatternAnalytics.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_ADAE_VALPerformanceAnalytics.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_ADCCF_DataCollection.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29548_SDD_BDT.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29548_SDD_DDContext.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29548_SDD_DataStorage.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29548_SDD_PolicyConfiguration.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29548_SDD_TransmissionQualityMeasurement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29548_SDD_Transmission.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_Events.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_LocationHistoryInfoEvent.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_LocationReporting.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_LocationAreaInfoRetrieval.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_VALServiceAreaConfiguration.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_GroupManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_IdmParameterProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_KMParametersProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_NetworkResourceAdaptation.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_NetworkResourceMonitoring.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_UserProfileRetrieval.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29549_SS_VALServiceData.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29558_Eecs_EASInfoManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS24558_Eecs_ServiceProvisioning.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29257_UAE_C2OperationModeManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29257_UAE_ChangeUSSManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29257_UAE_DAASupport.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29257_UAE_FlightPathMonitoring.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29257_UAE_NTZManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29257_UAE_FlightRouteSupport.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29257_UAE_RealtimeUAVStatus.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29257_UAE_UAVDynamicInfo.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_HDMapDynamicInfo.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_ServiceContinuity.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_ApplicationRequirement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_DynamicGroup.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_MessageDelivery.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_PC5ProvisioningRequirement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_ServiceAndQoSControlInfo.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_SessionOrientedService.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_V2PApplicationRequirement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29486_VAE_V2VConfigRequirement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29522_ECSAddress.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_EventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29517_Naf_EventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS26512_EventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_TrafficInfluenceData.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29519_Application_Data.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29519_Exposure_Data.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29369_Nadm_DM.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29369_Nadm_Sec.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29569_Naiotf_AIoT.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_Inference.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29530_Naf_Inference.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_EventsSubscription.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_Training.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29530_Naf_Training.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_VFLInference.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_VFLInference.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29591_Nnef_VFLTraining.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_VFLTraining.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_AnalyticsInfo.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_DataManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_MLModelMonitor.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_MLModelProvision.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_MLModelTraining.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_RoamingAnalytics.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29520_Nnwdaf_RoamingData.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29576_Nmfaf_3daDataManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29576_Nmfaf_3caDataManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29576_Nmfaf_ContextManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_API_Provider_Management_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_API_Invoker_Management_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_Publish_Service_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_Discover_Service_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_Events_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_Security_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_AEF_Security_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_Access_Control_Policy_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_Auditing_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_Logging_API_Invocation_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_Open_Discover_Service_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29222_CAPIF_Routing_Info_API.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29574_Ndccf_DataManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29574_Ndccf_ContextManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29575_Nadrf_DataManagement.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29575_Nadrf_MLModelManagement.yaml
    # ADR-0276: NSACF (TS 29.536), this project's fifth Tier 2 NF -- Network Slice Admission
    # Control. Both of its real R19 API files, added together: the NSAC service itself and
    # its own event-exposure service, so the NF is generated from the complete YAML surface
    # rather than half of it.
    ${SBI_CODEGEN_SPECS_DIR}/TS29536_Nnsacf_NSAC.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29536_Nnsacf_SliceEventExposure.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29598_Nudsf_DataRepository.yaml
    ${SBI_CODEGEN_SPECS_DIR}/TS29598_Nudsf_Timer.yaml
)

file(GLOB_RECURSE SBI_CODEGEN_TOOL_SOURCES
    ${CMAKE_SOURCE_DIR}/tools/sbi-codegen/*.py
    ${CMAKE_SOURCE_DIR}/tools/sbi-codegen/templates/*.j2
)

# Real bug found and fixed (2026-08-16, while adding TS29519_Policy_Data.yaml as a pilot file):
# generate.py only ever WRITES files, never deletes ones from a previous run -- so a pilot-file-
# list change that moves a type from its own standalone header into a merged SCC group (or vice
# versa, see render.py's own module docstring on SCC grouping) leaves the OLD, now-stale header
# behind on disk. file(GLOB) below then picks up BOTH the stale standalone header and the new
# merged one, and the same types get compiled twice -- a real, reproducible "redefinition of
# struct" build failure, not a hypothetical one. Removing the whole output directory first, both
# here and in the build-time add_custom_command below, makes every regeneration a clean one --
# this was already flagged as a known limitation in this file's own header comment before being
# actually hit; fixed properly (clean-slate regeneration) rather than left as a recurring trap.
#
# Refined 2026-09-14 (ADR-0360, found while it cost an hour): the clean slate is now achieved by
# generating into a staging directory and syncing it over the real one with
# tools/sbi-codegen/sync_generated.py -- stale files are still deleted, but files whose bytes did
# not change keep their timestamps, so a reconfigure no longer forces Ninja to recompile every
# generated translation unit and every NF that links them.
set(SBI_GENERATED_STAGING_DIR ${SBI_GENERATED_DIR}.staging)
set(SBI_CODEGEN_SYNC ${CMAKE_SOURCE_DIR}/tools/sbi-codegen/sync_generated.py)
file(REMOVE_RECURSE ${SBI_GENERATED_STAGING_DIR})

# Run once at configure time so the file(GLOB) below has output to find.
execute_process(
    COMMAND python3 ${SBI_CODEGEN_SCRIPT}
            ${SBI_CODEGEN_PILOT_FILES}
            --specs-dir ${SBI_CODEGEN_SPECS_DIR}
            --out ${SBI_GENERATED_STAGING_DIR}
    RESULT_VARIABLE SBI_CODEGEN_RESULT
)
if(NOT SBI_CODEGEN_RESULT EQUAL 0)
    message(FATAL_ERROR "tools/sbi-codegen/generate.py failed at configure time (see output above)")
endif()
execute_process(
    COMMAND python3 ${SBI_CODEGEN_SYNC} ${SBI_GENERATED_STAGING_DIR} ${SBI_GENERATED_DIR}
    RESULT_VARIABLE SBI_CODEGEN_SYNC_RESULT
)
if(NOT SBI_CODEGEN_SYNC_RESULT EQUAL 0)
    message(FATAL_ERROR "tools/sbi-codegen/sync_generated.py failed at configure time")
endif()

file(GLOB SBI_GENERATED_SOURCES ${SBI_GENERATED_DIR}/*.cpp)
file(GLOB SBI_GENERATED_HEADERS ${SBI_GENERATED_DIR}/*.hpp)

# Re-run automatically on rebuild whenever the generator, its templates, or
# the pilot YAML change.
add_custom_command(
    OUTPUT ${SBI_GENERATED_DIR}/.stamp
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${SBI_GENERATED_STAGING_DIR}
    COMMAND python3 ${SBI_CODEGEN_SCRIPT}
            ${SBI_CODEGEN_PILOT_FILES}
            --specs-dir ${SBI_CODEGEN_SPECS_DIR}
            --out ${SBI_GENERATED_STAGING_DIR}
    COMMAND python3 ${SBI_CODEGEN_SYNC} ${SBI_GENERATED_STAGING_DIR} ${SBI_GENERATED_DIR}
    COMMAND ${CMAKE_COMMAND} -E touch ${SBI_GENERATED_DIR}/.stamp
    DEPENDS ${SBI_CODEGEN_TOOL_SOURCES} ${SBI_CODEGEN_PILOT_PATHS} ${SBI_CODEGEN_SYNC}
    COMMENT "Regenerating SBI DTOs from 3GPP R19 OpenAPI YAML (tools/sbi-codegen)"
)
add_custom_target(sbi_codegen_run DEPENDS ${SBI_GENERATED_DIR}/.stamp)

add_library(sbi_generated STATIC ${SBI_GENERATED_SOURCES})
add_dependencies(sbi_generated sbi_codegen_run)
target_include_directories(sbi_generated PUBLIC ${SBI_GENERATED_DIR})
target_link_libraries(sbi_generated PUBLIC sbi_core)
target_compile_features(sbi_generated PUBLIC cxx_std_23)
# Generated code doesn't get the hand-written-code warning treatment.
target_compile_options(sbi_generated PRIVATE -w)
