{{/*
The NF's config: the generated files/nssms.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "nssms.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/nssms.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
