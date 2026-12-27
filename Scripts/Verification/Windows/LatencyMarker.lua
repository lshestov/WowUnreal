local targetTrials = %TRIALS%
local desiredLag = %LAG%
local completed = 0
local ready = false
local readyTime
local frame = CreateFrame('Frame', 'QAPresentationMarker', UIParent)
frame:SetSize(64, 64)
frame:SetFrameStrata('TOOLTIP')
frame:SetFrameLevel(100)
frame:SetPoint('CENTER', UIParent, 'CENTER', 0, 0)
local marker = frame:CreateTexture(nil, 'OVERLAY')
marker:SetAllPoints(frame)
marker:SetTexture(1, 0, 0, 1)

frame:SetScript('OnUpdate', function(self)
    if not PlayerFrame or not PlayerFrame:IsVisible() then return end
    if not readyTime then
        SetCVar('gxVSync', 1)
        SetCVar('gxFixLag', desiredLag)
        SetCVar('gxTripleBuffer', 0)
        readyTime = GetTime() + 2
        return
    end
    if GetTime() < readyTime then return end
    assert(tonumber(GetCVar('gxFixLag')) == desiredLag and GetCVarBool('gxVSync') and not GetCVarBool('gxTripleBuffer'))
    self:SetScript('OnUpdate', nil)
    self:EnableKeyboard(true)
    ready = true
    print(string.format('QA_LATENCY_READY lag=%d refresh=%s', desiredLag, GetCVar('gxRefresh')))
end)

frame:SetScript('OnKeyDown', function(_, key)
    if not ready then return end
    if key == 'F9' then
        assert(completed < targetTrials)
        completed = completed + 1
        if completed % 2 == 1 then marker:SetTexture(0, 1, 0, 1) else marker:SetTexture(1, 0, 0, 1) end
    elseif key == 'F10' then
        assert(completed == targetTrials)
        print(string.format('QA_LATENCY_DONE lag=%d trials=%d', desiredLag, completed))
        Quit()
    end
end)
